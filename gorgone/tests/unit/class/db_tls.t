#!/usr/bin/perl

use strict;
use warnings;
use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use FindBin;
use lib "$FindBin::Bin/../../../";
use gorgone::class::db;
use tests::unit::lib::mockLogger;
use tests::unit::lib::fakeMysqlServer;

sub new_db {
    my ($dsn) = @_;
    return gorgone::class::db->new(dsn => $dsn, user => 'gorgone_user', password => 'gorgone_secret', logger => centreon::common::logger->new());
}

sub option_file {
    my ($db) = @_;
    open(my $fh, '<', $db->{tls_option_file}->filename) or return '';
    local $/;
    my $content = <$fh>;
    close($fh);
    return $content;
}

sub parse_dsn {
    is(gorgone::class::db::parse_mysql_dsn('centreon'), { database => 'centreon' }, 'database name alone');
    is(gorgone::class::db::parse_mysql_dsn('database=c;host=db;port=3307;mysql_ssl=1'),
        { database => 'c', host => 'db', port => 3307, mysql_ssl => 1 }, 'documented attributes');
    is(gorgone::class::db::parse_mysql_dsn('hostname=db;dbname=c'), { database => 'c', host => 'db' }, 'dbname and hostname aliases');
    is(gorgone::class::db::parse_mysql_dsn('db=c;host=db:port=3306'), { database => 'c', host => 'db:port=3306' },
        'db alias, the host attribute keeps its port');
    is(gorgone::class::db::parse_mysql_dsn('host=db;mysql_ssl_ca_file=/etc/ssl/ca.pem;'),
        { host => 'db', mysql_ssl_ca_file => '/etc/ssl/ca.pem' }, 'values with / and a trailing ;');

    is([gorgone::class::db::parse_mysql_host('db.example.com')], ['db.example.com', undef], 'host name');
    is([gorgone::class::db::parse_mysql_host('10.0.0.1:3307')], ['10.0.0.1', 3307], 'host:port');
    is([gorgone::class::db::parse_mysql_host('db:port=3307')], ['db', 3307], 'host:port=port, written by the Centreon installation');
    is([gorgone::class::db::parse_mysql_host('[fd00::1]')], ['fd00::1', undef], 'IPv6 address');
    is([gorgone::class::db::parse_mysql_host('[fd00::1]:3307')], ['fd00::1', 3307], 'IPv6 address and port');
    for my $host ('db:port', 'db:3307:dbname=c', 'fd00::1', '[db]x') {
        is([gorgone::class::db::parse_mysql_host($host)], [], "host not understood: $host");
    }
}

sub dsn_without_tls_change {
    for my $dsn ('mysql:host=db;port=3306;dbname=centreon',
        'mysql:host=db;port=3306;dbname=centreon;mysql_ssl=1;mysql_ssl_ca_file=/ca.pem;mysql_ssl_verify_server_cert=1',
        'SQLite:dbname=/tmp/gorgone.sdb') {
        is([new_db($dsn)->tls_dsn(dsn => $dsn)], [0, $dsn], "DSN not changed and no TLS probe: $dsn");
    }
}

sub tls_without_verification {
    my $mock = mock 'gorgone::class::db' => (override => [mysql_client_library => sub { 'mariadb' }]);

    my $server = tests::unit::lib::fakeMysqlServer->new();
    my $dsn = 'mysql:host=127.0.0.1:port=' . $server->port . ';dbname=centreon;mysql_ssl=1;mysql_ssl_client_cert=/c.pem;mysql_ssl_client_key=/k.pem';
    my $db = new_db($dsn);
    my ($status, $new_dsn) = $db->tls_dsn(dsn => $dsn);
    $server->stop();
    is($status, 0, 'MariaDB Connector/C: TLS without verification');
    is($new_dsn, 'mysql:database=centreon;host=127.0.0.1;port=' . $server->port
        . ';mysql_read_default_file=' . $db->{tls_option_file}->filename . ';mysql_read_default_group=gorgone',
        'mysql_ssl* attributes are replaced by the option file');
    is(option_file($db), "[gorgone]\ntls-fp=" . $server->fingerprint . "\nssl-cert=/c.pem\nssl-key=/k.pem\n",
        'the option file pins the server certificate fingerprint');
    is((stat($db->{tls_option_file}->filename))[2] & 07777, 0600, 'the option file is only readable by gorgone');

    # libmysqlclient: no fingerprint probe, nothing listens on these ports
    $mock->override(mysql_client_library => sub { 'mysql' });
    for $dsn ('mysql:host=127.0.0.1;port=1;dbname=centreon;mysql_ssl=1', 'mysql:host=localhost;dbname=centreon;mysql_ssl=1') {
        is([new_db($dsn)->tls_dsn(dsn => $dsn)], [0, $dsn], "libmysqlclient: DSN not changed, it enforces TLS by itself: $dsn");
    }

    $mock->override(mysql_client_library => sub { undef });
    $dsn = 'mysql:host=127.0.0.1;port=1;dbname=centreon;mysql_ssl=1';
    ($status, my $error) = new_db($dsn)->tls_dsn(dsn => $dsn);
    is($status, -1, 'unknown client library is refused');
    like($error, qr/cannot find the MySQL client library/, 'unknown client library error');
}

sub tls_without_verification_errors {
    my $mock = mock 'gorgone::class::db' => (override => [mysql_client_library => sub { 'mariadb' }]);

    my $dsn = 'mysql:host=db:3306:dbname=centreon;mysql_ssl=1';
    my ($status, $error) = new_db($dsn)->tls_dsn(dsn => $dsn);
    is($status, -1, 'host not understood is refused');
    like($error, qr/cannot read the host of the DSN 'db:3306:dbname=centreon'/, 'host not understood error');

    # Unix socket: no fingerprint probe, nothing listens
    for my $dsn ('mysql:host=localhost;dbname=centreon;mysql_ssl=1', 'mysql:dbname=centreon;mysql_ssl=1',
        'mysql:host=db;mysql_socket=/run/mysqld/mysqld.sock;dbname=centreon;mysql_ssl=1') {
        is([new_db($dsn)->tls_dsn(dsn => $dsn)], [0, $dsn], "Unix socket: DSN not changed: $dsn");
    }

    my $server = tests::unit::lib::fakeMysqlServer->new();
    $dsn = 'mysql:host=127.0.0.1;port=' . $server->port . ';dbname=centreon;mysql_ssl=1;mysql_read_default_file=/etc/my.cnf';
    ($status, $error) = new_db($dsn)->tls_dsn(dsn => $dsn);
    $server->stop();
    is($status, -1, 'mysql_read_default_file is refused');
    like($error, qr/mysql_read_default_file and mysql_read_default_group cannot be used/, 'mysql_read_default_file error');
}

sub connect_server_without_tls {
    # two connections: the fingerprint probe, and DBD::mysql if gorgone did not stop
    my $server = tests::unit::lib::fakeMysqlServer->new(tls => 0, connections => 2);
    my $db = new_db('mysql:host=127.0.0.1;port=' . $server->port . ';dbname=centreon;mysql_ssl=1');
    is($db->connect(), -1, 'TLS enabled and a server without TLS: the connection fails');
    # gorgone message with MariaDB Connector/C, libmysqlclient message otherwise
    like($db->{lastError}, qr/database server does not offer TLS|SSL is required but the server doesn't support it/,
        'the error explains that the server does not offer TLS');
    $server->stop();
    is($server->received, '', 'no credentials are sent');
}

sub connect_server_with_tls {
    # the fake server stops after the authentication packet, which it receives inside TLS
    my $server = tests::unit::lib::fakeMysqlServer->new(connections => 2);
    my $db = new_db('mysql:host=127.0.0.1;port=' . $server->port . ';dbname=centreon;mysql_ssl=1');
    is($db->connect(), -1, 'the fake server does not answer the authentication');
    $server->stop();
    like($server->received, qr/gorgone_user/, 'DBD::mysql sends the authentication inside TLS');
}

parse_dsn();
dsn_without_tls_change();
tls_without_verification();
tls_without_verification_errors();
connect_server_without_tls();
connect_server_with_tls();
done_testing();
