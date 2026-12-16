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

package centreon::common::mysqltls;

# TLS for the connections to a MySQL/MariaDB database made with DBD::mysql, shared by Gorgone and the other
# Centreon Perl tools: read the certificate fingerprint of the database server, and build the DSN that enforces
# TLS without certificate verification when DBD::mysql cannot do it by itself.

use strict;
use warnings;
use DBI;
use File::Temp;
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

# MySQL client library DBD::mysql is built against: 'mariadb' (MariaDB Connector/C, Debian) or
# 'mysql' (libmysqlclient, EL). DBD::mysql 4.x cannot tell it before a connection, so look at the
# library loaded in the process.
sub client_library {
    DBI->install_driver('mysql');
    open(my $fh, '<', '/proc/self/maps') or return undef;
    my $library;
    while (my $line = <$fh>) {
        if ($line =~ m{/libmariadb[^/]*$}) {
            $library = 'mariadb';
            last;
        }
        if ($line =~ m{/libmysqlclient[^/]*$}) {
            $library = 'mysql';
            last;
        }
    }
    close($fh);
    return $library;
}

# Attributes of a DBD::mysql DSN without the "mysql:" prefix, in the syntax documented by DBD::mysql
# (https://metacpan.org/pod/DBD::mysql#connect): name=value attributes separated by ";", a database name
# alone, "database" or its aliases "db" and "dbname", "host" or its alias "hostname".
# Returns a hash reference.
sub parse_dsn {
    my ($dsn) = @_;

    my %attributes;
    foreach my $attribute (split(/;/, $dsn)) {
        next if ($attribute eq '');
        if ($attribute !~ /^([^=]*)=(.*)$/) {
            $attributes{database} = $attribute;
            next;
        }
        my ($name, $value) = ($1, $2);
        $name = 'database' if ($name eq 'db' || $name eq 'dbname');
        $name = 'host' if ($name eq 'hostname');
        $attributes{$name} = $value;
    }
    return \%attributes;
}

# Host and port of a DBD::mysql DSN host attribute: "name", "name:port", "[IPv6]" or "[IPv6]:port"
# (documented by DBD::mysql), or "name:port=port" (written by the Centreon installation).
# Returns (host, port) with an undefined port when not given, or an empty list if the host is not understood.
sub parse_host {
    my ($host) = @_;

    return ($1, $2) if ($host =~ /^\[([0-9a-fA-F:.]+)\](?::(?:port=)?(\d+))?$/);
    return ($1, $2) if ($host =~ /^([^:\[\]]+)(?::(?:port=)?(\d+))?$/);
    return ();
}

# TLS without certificate verification: mysql_ssl=1 without mysql_ssl_verify_server_cert=1.
# Built against MariaDB Connector/C, DBD::mysql cannot enforce TLS without verifying the certificate on a
# TCP connection (4.053 fails, 4.055 verifies it). So the
# fingerprint of the server certificate is read first, which also refuses a server without TLS before any
# credential is sent, and pinned with the Connector/C tls-fp option: the connection is then encrypted, and
# stops before the authentication if the server presents another certificate.
# libmysqlclient enforces TLS without verification by itself (ssl-mode REQUIRED): the DSN is not changed.
#
# - dsn: DSN of DBD::mysql, with the "mysql:" prefix
# Returns (0, dsn to use, option file) or (-1, error). The option file is only set when the DSN has been
# changed: it is a File::Temp object that the caller keeps as long as the connection is used, as DBD::mysql
# reads it again if it reconnects.
sub tls_dsn {
    my (%options) = @_;

    my ($dsn) = $options{dsn} =~ /^mysql:(.*)$/i;
    return (0, $options{dsn}) if (!defined($dsn));
    my %attributes = %{parse_dsn($dsn)};
    return (0, $options{dsn})
        if (!$attributes{mysql_ssl} || $attributes{mysql_ssl_verify_server_cert} || $attributes{mysql_ssl_optional});

    my $library = client_library();
    return (0, $options{dsn}) if (defined($library) && $library eq 'mysql');
    return (-1, 'cannot find the MySQL client library used by DBD::mysql') if (!defined($library));

    # Unix socket (no host or localhost): DBD::mysql 4.055 enforces TLS without verifying the certificate by itself
    my ($host, $port) = defined($attributes{host}) && $attributes{host} ne '' ? parse_host($attributes{host}) : ('');
    return (-1, "cannot read the host of the DSN '$attributes{host}'") if (!defined($host));
    return (0, $options{dsn}) if ($host eq '' || $host eq 'localhost' || defined($attributes{mysql_socket}));
    $port = $attributes{port} if (defined($attributes{port}) && $attributes{port} ne '');
    $attributes{host} = $host;
    $attributes{port} = $port if (defined($port));

    my ($status, $fingerprint) = get_server_fingerprint(
        host => $host,
        port => $port,
        timeout => $attributes{mysql_connect_timeout}
    );
    return (-1, $fingerprint) if ($status == -1);

    if (defined($attributes{mysql_read_default_file}) || defined($attributes{mysql_read_default_group})) {
        return (-1, 'mysql_read_default_file and mysql_read_default_group cannot be used with TLS without certificate verification');
    }

    my $option_file = File::Temp->new(TEMPLATE => 'centreon-db-tls-XXXXXX', TMPDIR => 1);
    my $content = "[centreon]\ntls-fp=$fingerprint\n";
    $content .= "ssl-cert=$attributes{mysql_ssl_client_cert}\n" if (defined($attributes{mysql_ssl_client_cert}));
    $content .= "ssl-key=$attributes{mysql_ssl_client_key}\n" if (defined($attributes{mysql_ssl_client_key}));
    $content .= "ssl-cipher=$attributes{mysql_ssl_cipher}\n" if (defined($attributes{mysql_ssl_cipher}));
    print {$option_file} $content;
    $option_file->flush();

    # DBD::mysql only uses the mysql_ssl* attributes with mysql_ssl=1, which must not be set here
    $attributes{host} = '[' . $host . ']' if ($host =~ /:/);
    my @dsn = map { "$_=$attributes{$_}" } grep { !/^mysql_ssl/ } sort keys %attributes;
    push @dsn, 'mysql_read_default_file=' . $option_file->filename, 'mysql_read_default_group=centreon';
    return (0, 'mysql:' . join(';', @dsn), $option_file);
}

1;
