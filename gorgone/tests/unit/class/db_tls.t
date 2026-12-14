#!/usr/bin/perl

use strict;
use warnings;
use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use FindBin;
use lib "$FindBin::Bin/../../../";
use lib "$FindBin::Bin/../../../../perl-libs/lib";
use gorgone::class::db;
use tests::unit::lib::mockLogger;
use t::lib::fakeMysqlServer;

# The TLS handling itself is tested with centreon::common::mysqltls (perl-libs/lib/t/common/mysqltls.t)

sub new_db {
    my ($dsn) = @_;
    return gorgone::class::db->new(dsn => $dsn, user => 'gorgone_user', password => 'gorgone_secret', logger => centreon::common::logger->new());
}

sub tls_dsn_keeps_the_option_file {
    my $mock = mock 'centreon::common::mysqltls' => (override => [client_library => sub { 'mariadb' }]);

    my $server = t::lib::fakeMysqlServer->new();
    my $dsn = 'mysql:host=127.0.0.1:port=' . $server->port . ';dbname=centreon;mysql_ssl=1';
    my $db = new_db($dsn);
    my ($status, $new_dsn) = $db->tls_dsn(dsn => $dsn);
    $server->stop();
    is($status, 0, 'TLS without verification');
    ok(defined($db->{tls_option_file}) && -f $db->{tls_option_file}->filename, 'the option file is kept while the object lives');
    like($new_dsn, qr/mysql_read_default_file=\Q@{[$db->{tls_option_file}->filename]}\E/, 'the DSN reads the option file');

    $dsn = 'mysql:host=127.0.0.1;port=1;dbname=centreon;mysql_ssl=1;mysql_ssl_verify_server_cert=1;mysql_ssl_ca_file=/ca.pem';
    $db = new_db($dsn);
    is([$db->tls_dsn(dsn => $dsn)], [0, $dsn], 'DSN with certificate verification is not changed');
    ok(!defined($db->{tls_option_file}), 'no option file');
}

sub connect_server_without_tls {
    # two connections: the fingerprint probe, and DBD::mysql if gorgone did not stop
    my $server = t::lib::fakeMysqlServer->new(tls => 0, connections => 2);
    my $db = new_db('mysql:host=127.0.0.1;port=' . $server->port . ';dbname=centreon;mysql_ssl=1');
    is($db->connect(), -1, 'TLS enabled and a server without TLS: the connection fails');
    # message of centreon::common::mysqltls with MariaDB Connector/C, libmysqlclient message otherwise
    like($db->{lastError}, qr/database server does not offer TLS|SSL is required but the server doesn't support it/,
        'the error explains that the server does not offer TLS');
    $server->stop();
    is($server->received, '', 'no credentials are sent');
}

sub connect_server_with_tls {
    # the fake server stops after the authentication packet, which it receives inside TLS
    my $server = t::lib::fakeMysqlServer->new(connections => 2);
    my $db = new_db('mysql:host=127.0.0.1;port=' . $server->port . ';dbname=centreon;mysql_ssl=1');
    is($db->connect(), -1, 'the fake server does not answer the authentication');
    $server->stop();
    like($server->received, qr/gorgone_user/, 'DBD::mysql sends the authentication inside TLS');
}

tls_dsn_keeps_the_option_file();
connect_server_without_tls();
connect_server_with_tls();
done_testing();
