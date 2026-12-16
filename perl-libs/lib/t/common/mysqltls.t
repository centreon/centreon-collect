#!/usr/bin/perl

use strict;
use warnings;
use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use FindBin;
use lib "$FindBin::Bin/../../";
use centreon::common::mysqltls;
use t::lib::fakeMysqlServer;

sub option_file {
    my ($option_file) = @_;
    open(my $fh, '<', $option_file->filename) or return '';
    local $/;
    my $content = <$fh>;
    close($fh);
    return $content;
}

sub fingerprint_of_tls_server {
    my $server = t::lib::fakeMysqlServer->new();
    my ($status, $fingerprint) = centreon::common::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $server->port, timeout => 5);
    $server->stop();
    is($status, 0, 'fingerprint of a server offering TLS');
    is($fingerprint, $server->fingerprint('sha256'), 'sha256 fingerprint in the openssl format');
    is($server->received, '', 'nothing is sent after the TLS handshake');

    $server = t::lib::fakeMysqlServer->new();
    ($status, $fingerprint) = centreon::common::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $server->port, algorithm => 'sha1');
    $server->stop();
    is([$status, $fingerprint], [0, $server->fingerprint('sha1')], 'sha1 fingerprint');
}

sub server_without_tls {
    my $server = t::lib::fakeMysqlServer->new(tls => 0);
    my ($status, $error) = centreon::common::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $server->port, timeout => 5);
    $server->stop();
    is($status, -1, 'a server without TLS is refused');
    like($error, qr/database server does not offer TLS/, 'error message explains that TLS is not offered');
}

sub server_errors {
    my $server = t::lib::fakeMysqlServer->new(error => "Host '10.0.0.1' is blocked");
    my ($status, $error) = centreon::common::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $server->port, timeout => 5);
    $server->stop();
    is($status, -1, 'server error packet');
    like($error, qr/server error 1130: Host '10.0.0.1' is blocked/, 'server error message is reported');

    my $listen = IO::Socket::INET->new(LocalAddr => '127.0.0.1', LocalPort => 0, Listen => 1);
    my $port = $listen->sockport();
    close($listen);
    ($status, $error) = centreon::common::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $port, timeout => 5);
    is($status, -1, 'nothing listening');
    like($error, qr/cannot connect to 127.0.0.1:$port/, 'connection error is reported');

    # a server that accepts the connection but never answers
    $listen = IO::Socket::INET->new(LocalAddr => '127.0.0.1', LocalPort => 0, Listen => 1);
    ($status, $error) = centreon::common::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $listen->sockport, timeout => 1);
    is($status, -1, 'silent server');
    like($error, qr/timeout while reading the server handshake/, 'timeout is reported');
    close($listen);
}

sub parse_dsn {
    is(centreon::common::mysqltls::parse_dsn('centreon'), { database => 'centreon' }, 'database name alone');
    is(centreon::common::mysqltls::parse_dsn('database=c;host=db;port=3307;mysql_ssl=1'),
        { database => 'c', host => 'db', port => 3307, mysql_ssl => 1 }, 'documented attributes');
    is(centreon::common::mysqltls::parse_dsn('hostname=db;dbname=c'), { database => 'c', host => 'db' }, 'dbname and hostname aliases');
    is(centreon::common::mysqltls::parse_dsn('db=c;host=db:port=3306'), { database => 'c', host => 'db:port=3306' },
        'db alias, the host attribute keeps its port');
    is(centreon::common::mysqltls::parse_dsn('host=db;mysql_ssl_ca_file=/etc/ssl/ca.pem;'),
        { host => 'db', mysql_ssl_ca_file => '/etc/ssl/ca.pem' }, 'values with / and a trailing ;');

    is([centreon::common::mysqltls::parse_host('db.example.com')], ['db.example.com', undef], 'host name');
    is([centreon::common::mysqltls::parse_host('10.0.0.1:3307')], ['10.0.0.1', 3307], 'host:port');
    is([centreon::common::mysqltls::parse_host('db:port=3307')], ['db', 3307], 'host:port=port, written by the Centreon installation');
    is([centreon::common::mysqltls::parse_host('[fd00::1]')], ['fd00::1', undef], 'IPv6 address');
    is([centreon::common::mysqltls::parse_host('[fd00::1]:3307')], ['fd00::1', 3307], 'IPv6 address and port');
    for my $host ('db:port', 'db:3307:dbname=c', 'fd00::1', '[db]x') {
        is([centreon::common::mysqltls::parse_host($host)], [], "host not understood: $host");
    }
}

sub dsn_without_tls_change {
    for my $dsn ('mysql:host=db;port=3306;dbname=centreon',
        'mysql:host=db;port=3306;dbname=centreon;mysql_ssl=1;mysql_ssl_ca_file=/ca.pem;mysql_ssl_verify_server_cert=1',
        'SQLite:dbname=/tmp/centreon.sdb') {
        is([centreon::common::mysqltls::tls_dsn(dsn => $dsn)], [0, $dsn], "DSN not changed and no TLS probe: $dsn");
    }
}

sub tls_without_verification {
    my $mock = mock 'centreon::common::mysqltls' => (override => [client_library => sub { 'mariadb' }]);

    my $server = t::lib::fakeMysqlServer->new();
    my $dsn = 'mysql:host=127.0.0.1:port=' . $server->port . ';dbname=centreon;mysql_ssl=1;mysql_ssl_client_cert=/c.pem;mysql_ssl_client_key=/k.pem';
    my ($status, $new_dsn, $file) = centreon::common::mysqltls::tls_dsn(dsn => $dsn);
    $server->stop();
    is($status, 0, 'MariaDB Connector/C: TLS without verification');
    is($new_dsn, 'mysql:database=centreon;host=127.0.0.1;port=' . $server->port
        . ';mysql_read_default_file=' . $file->filename . ';mysql_read_default_group=centreon',
        'mysql_ssl* attributes are replaced by the option file');
    is(option_file($file), "[centreon]\ntls-fp=" . $server->fingerprint . "\nssl-cert=/c.pem\nssl-key=/k.pem\n",
        'the option file pins the server certificate fingerprint');
    is((stat($file->filename))[2] & 07777, 0600, 'the option file is only readable by its owner');

    # libmysqlclient: no fingerprint probe, nothing listens on these ports
    $mock->override(client_library => sub { 'mysql' });
    for $dsn ('mysql:host=127.0.0.1;port=1;dbname=centreon;mysql_ssl=1', 'mysql:host=localhost;dbname=centreon;mysql_ssl=1') {
        is([centreon::common::mysqltls::tls_dsn(dsn => $dsn)], [0, $dsn], "libmysqlclient: DSN not changed, it enforces TLS by itself: $dsn");
    }

    $mock->override(client_library => sub { undef });
    $dsn = 'mysql:host=127.0.0.1;port=1;dbname=centreon;mysql_ssl=1';
    ($status, my $error) = centreon::common::mysqltls::tls_dsn(dsn => $dsn);
    is($status, -1, 'unknown client library is refused');
    like($error, qr/cannot find the MySQL client library/, 'unknown client library error');
}

sub tls_without_verification_errors {
    my $mock = mock 'centreon::common::mysqltls' => (override => [client_library => sub { 'mariadb' }]);

    my $dsn = 'mysql:host=db:3306:dbname=centreon;mysql_ssl=1';
    my ($status, $error) = centreon::common::mysqltls::tls_dsn(dsn => $dsn);
    is($status, -1, 'host not understood is refused');
    like($error, qr/cannot read the host of the DSN 'db:3306:dbname=centreon'/, 'host not understood error');

    # Unix socket: no fingerprint probe, nothing listens
    for my $dsn ('mysql:host=localhost;dbname=centreon;mysql_ssl=1', 'mysql:dbname=centreon;mysql_ssl=1',
        'mysql:host=db;mysql_socket=/run/mysqld/mysqld.sock;dbname=centreon;mysql_ssl=1') {
        is([centreon::common::mysqltls::tls_dsn(dsn => $dsn)], [0, $dsn], "Unix socket: DSN not changed: $dsn");
    }

    my $server = t::lib::fakeMysqlServer->new();
    $dsn = 'mysql:host=127.0.0.1;port=' . $server->port . ';dbname=centreon;mysql_ssl=1;mysql_read_default_file=/etc/my.cnf';
    ($status, $error) = centreon::common::mysqltls::tls_dsn(dsn => $dsn);
    $server->stop();
    is($status, -1, 'mysql_read_default_file is refused');
    like($error, qr/mysql_read_default_file and mysql_read_default_group cannot be used/, 'mysql_read_default_file error');
}

fingerprint_of_tls_server();
server_without_tls();
server_errors();
parse_dsn();
dsn_without_tls_change();
tls_without_verification();
tls_without_verification_errors();
done_testing();
