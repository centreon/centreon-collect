#
# Copyright 2026 Centreon (http://www.centreon.com/)
#
# Centreon is a full-fledged industry-strength solution that meets
# the needs in IT infrastructure and application monitoring for
# service performance.
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

package gorgone::class::mysqltls;

use strict;
use warnings;
use IO::Select;
use IO::Socket::IP;
use IO::Socket::SSL;

use constant {
    CLIENT_LONG_PASSWORD     => 0x00000001,
    CLIENT_PROTOCOL_41       => 0x00000200,
    CLIENT_SSL               => 0x00000800,
    CLIENT_SECURE_CONNECTION => 0x00008000
};

# Read one MySQL protocol packet: 3 bytes length, 1 byte sequence id, payload.
sub read_packet {
    my (%options) = @_;

    my $select = IO::Select->new($options{socket});
    my $data = '';
    my $length;
    while (!defined($length) || length($data) < $length + 4) {
        return (-1, 'timeout while reading the server handshake') if (!$select->can_read($options{timeout}));
        my $read = sysread($options{socket}, $data, 4096, length($data));
        return (-1, 'connection closed by the server during the handshake') if (!$read);
        $length = unpack('V', substr($data, 0, 3) . "\0") if (!defined($length) && length($data) >= 4);
    }

    return (0, substr($data, 4, $length));
}

# Connect to a MySQL/MariaDB server, ask for TLS as a client would do before the authentication,
# and return the fingerprint of the certificate presented by the server. No credentials are sent.
# The server certificate is not verified: the caller pins the fingerprint for the real connection.
# Returns (0, 'AB:CD:...') or (-1, error message). The connection is refused if the server does not offer TLS.
sub get_server_fingerprint {
    my (%options) = @_;

    my $host = $options{host};
    my $port = defined($options{port}) && $options{port} ne '' ? $options{port} : 3306;
    my $timeout = defined($options{timeout}) ? $options{timeout} : 10;
    my $algorithm = defined($options{algorithm}) ? $options{algorithm} : 'sha256';

    my $socket = IO::Socket::IP->new(PeerHost => $host, PeerPort => $port, Timeout => $timeout);
    return (-1, "cannot connect to $host:$port: $@") if (!defined($socket));

    my ($status, $handshake) = read_packet(socket => $socket, timeout => $timeout);
    if ($status == -1) {
        close($socket);
        return (-1, "$host:$port: $handshake");
    }

    my $protocol = ord(substr($handshake, 0, 1));
    if ($protocol == 0xff) {
        close($socket);
        # error packet: 0xff, 2 bytes error code, message
        return (-1, "$host:$port: server error " . unpack('v', substr($handshake, 1, 2)) . ': ' . substr($handshake, 3));
    }
    if ($protocol != 10 || $handshake !~ /^.[^\0]*\0.{4}.{8}\0(..)/s) {
        close($socket);
        return (-1, "$host:$port: unsupported MySQL protocol handshake");
    }
    my $capabilities = unpack('v', $1);
    if (!($capabilities & CLIENT_SSL)) {
        close($socket);
        return (-1, "$host:$port: TLS is enabled in the connection configuration but the database server does not offer TLS");
    }

    # SSLRequest packet, sequence id 1: capabilities, max packet size, character set, 23 bytes reserved
    my $request = pack(
        'VVCx23',
        CLIENT_LONG_PASSWORD | CLIENT_PROTOCOL_41 | CLIENT_SSL | CLIENT_SECURE_CONNECTION,
        16777216,
        0x21
    );
    syswrite($socket, substr(pack('V', length($request)), 0, 3) . "\x01" . $request);

    if (!IO::Socket::SSL->start_SSL(
        $socket,
        SSL_verify_mode => SSL_VERIFY_NONE,
        Timeout => $timeout
    )) {
        my $error = $SSL_ERROR;
        close($socket);
        return (-1, "$host:$port: TLS handshake failed: $error");
    }

    my $fingerprint = $socket->get_fingerprint($algorithm);
    $socket->close();
    return (-1, "$host:$port: cannot get the server certificate fingerprint") if (!defined($fingerprint));

    # IO::Socket::SSL returns 'sha256$abcd...', the MySQL client libraries and openssl use 'AB:CD:...'
    $fingerprint =~ s/^.*\$//;
    $fingerprint = join(':', unpack('(A2)*', uc($fingerprint)));
    return (0, $fingerprint);
}

1;
