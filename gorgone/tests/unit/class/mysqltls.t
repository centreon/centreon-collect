#!/usr/bin/perl

use strict;
use warnings;
use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use FindBin;
use lib "$FindBin::Bin/../../../";
use gorgone::class::mysqltls;
use tests::unit::lib::fakeMysqlServer;

sub fingerprint_of_tls_server {
    my $server = tests::unit::lib::fakeMysqlServer->new();
    my ($status, $fingerprint) = gorgone::class::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $server->port, timeout => 5);
    $server->stop();
    is($status, 0, 'fingerprint of a server offering TLS');
    is($fingerprint, $server->fingerprint('sha256'), 'sha256 fingerprint in the openssl format');
    is($server->received, '', 'nothing is sent after the TLS handshake');

    $server = tests::unit::lib::fakeMysqlServer->new();
    ($status, $fingerprint) = gorgone::class::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $server->port, algorithm => 'sha1');
    $server->stop();
    is([$status, $fingerprint], [0, $server->fingerprint('sha1')], 'sha1 fingerprint');
}

sub server_without_tls {
    my $server = tests::unit::lib::fakeMysqlServer->new(tls => 0);
    my ($status, $error) = gorgone::class::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $server->port, timeout => 5);
    $server->stop();
    is($status, -1, 'a server without TLS is refused');
    like($error, qr/database server does not offer TLS/, 'error message explains that TLS is not offered');
}

sub server_errors {
    my $server = tests::unit::lib::fakeMysqlServer->new(error => "Host '10.0.0.1' is blocked");
    my ($status, $error) = gorgone::class::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $server->port, timeout => 5);
    $server->stop();
    is($status, -1, 'server error packet');
    like($error, qr/server error 1130: Host '10.0.0.1' is blocked/, 'server error message is reported');

    my $listen = IO::Socket::INET->new(LocalAddr => '127.0.0.1', LocalPort => 0, Listen => 1);
    my $port = $listen->sockport();
    close($listen);
    ($status, $error) = gorgone::class::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $port, timeout => 5);
    is($status, -1, 'nothing listening');
    like($error, qr/cannot connect to 127.0.0.1:$port/, 'connection error is reported');

    # a server that accepts the connection but never answers
    $listen = IO::Socket::INET->new(LocalAddr => '127.0.0.1', LocalPort => 0, Listen => 1);
    ($status, $error) = gorgone::class::mysqltls::get_server_fingerprint(host => '127.0.0.1', port => $listen->sockport, timeout => 1);
    is($status, -1, 'silent server');
    like($error, qr/timeout while reading the server handshake/, 'timeout is reported');
    close($listen);
}

fingerprint_of_tls_server();
server_without_tls();
server_errors();
done_testing();
