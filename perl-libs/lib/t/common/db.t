#!/usr/bin/perl

use strict;
use warnings;
use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use FindBin;
use lib "$FindBin::Bin/../../";
use centreon::common::db;
use t::lib::fakeMysqlServer;

package FakeLogger {
    sub new { return bless { errors => [] }, shift; }
    sub writeLogError { my ($self, $message) = @_; push @{ $self->{errors} }, $message; }
}

# Connections made through DBI->connect, with the DSN and the user
my @connections;
sub mock_connect {
    my ($instance) = @_;
    @connections = ();
    return mock 'DBI' => (
        override => [
            connect => sub {
                my ($class, $dsn, $user, $password) = @_;
                push @connections, { dsn => $dsn, user => $user, password => $password };
                return $instance;
            }
        ]
    );
}

sub legacy_connection {
    my $mock = mock_connect(bless({}, 'FakeHandle'));
    my $db = centreon::common::db->new(db => 'centreon', host => 'db', port => 3307, user => 'u', password => 'p', logger => FakeLogger->new());
    is($db->connect(), 0, 'connection with db, host and port');
    is(\@connections, [{ dsn => 'DBI:mysql:centreon:db:3307', user => 'u', password => 'p' }], 'legacy DSN is not changed');
}

sub dsn_connection {
    my $mock = mock_connect(bless({}, 'FakeHandle'));
    my $dsn = 'mysql:host=db;port=3306;dbname=centreon;mysql_ssl=1;mysql_ssl_ca_file=/ca.pem;mysql_ssl_verify_server_cert=1';
    my $db = centreon::common::db->new(dsn => $dsn, user => 'u', password => 'p', logger => FakeLogger->new());
    is($db->dsn(), $dsn, 'dsn accessor');
    is($db->connect(), 0, 'connection with a DSN');
    is(\@connections, [{ dsn => 'DBI:' . $dsn, user => 'u', password => 'p' }], 'the DSN is used as it is with certificate verification');

    $dsn = 'mysql:host=db;dbname=centreon';
    $db = centreon::common::db->new(dsn => $dsn, user => 'u', password => 'p', logger => FakeLogger->new());
    $db->connect();
    is($connections[-1]->{dsn}, 'DBI:' . $dsn, 'the DSN is used as it is without TLS');
}

sub tls_without_verification {
    my $tls = mock 'centreon::common::mysqltls' => (override => [client_library => sub { 'mariadb' }]);
    my $mock = mock_connect(bless({}, 'FakeHandle'));

    my $server = t::lib::fakeMysqlServer->new();
    my $db = centreon::common::db->new(
        dsn => 'mysql:host=127.0.0.1;port=' . $server->port . ';dbname=centreon;mysql_ssl=1', user => 'u', password => 'p', logger => FakeLogger->new()
    );
    is($db->connect(), 0, 'TLS without verification');
    $server->stop();
    ok(defined($db->{tls_option_file}), 'the option file is kept while the object lives');
    is($connections[0]->{dsn}, 'DBI:mysql:database=centreon;host=127.0.0.1;port=' . $server->port
        . ';mysql_read_default_file=' . $db->{tls_option_file}->filename . ';mysql_read_default_group=centreon',
        'the fingerprint of the server certificate is pinned');
    is($server->received, '', 'no credentials are sent to read the fingerprint');

    $db->dsn('mysql:host=db;dbname=centreon');
    ok(!defined($db->{tls_option_file}), 'a new DSN drops the option file');
}

sub server_without_tls {
    # nothing is sent to a server that does not offer TLS: DBI->connect must not be reached
    my $tls = mock 'centreon::common::mysqltls' => (override => [client_library => sub { 'mariadb' }]);
    my $mock = mock_connect(bless({}, 'FakeHandle'));

    my $server = t::lib::fakeMysqlServer->new(tls => 0);
    my $logger = FakeLogger->new();
    my $db = centreon::common::db->new(
        dsn => 'mysql:host=127.0.0.1;port=' . $server->port . ';dbname=centreon;mysql_ssl=1', user => 'u', password => 'p', logger => $logger
    );
    is($db->connect(), -1, 'TLS enabled and a server without TLS: the connection fails');
    $server->stop();
    is(\@connections, [], 'no connection with credentials');
    like($logger->{errors}->[0], qr/cannot connect to database mysql:host=127.0.0.1.*database server does not offer TLS/,
        'the error explains that the server does not offer TLS, with the DSN as the database name');
    is($server->received, '', 'no credentials are sent');
}

legacy_connection();
dsn_connection();
tls_without_verification();
server_without_tls();
done_testing();
