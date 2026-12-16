package tests::unit::lib::fakeMysqlServer;

# Minimal MySQL server for the unit tests: it sends a protocol 10 handshake, and if TLS is offered,
# accepts the SSLRequest and the TLS handshake with a self-signed certificate created on the fly.
# Everything the client sends after the TLS handshake, or after the server handshake when TLS is not
# offered, is written to a file, to check where credentials are sent.

use strict;
use warnings;
use File::Temp;
use IO::Select;
use IO::Socket::INET;
use IO::Socket::SSL;
use IO::Socket::SSL::Utils;
use Net::SSLeay;

sub new {
    my ($class, %options) = @_;
    my $self = {
        tls        => defined($options{tls}) ? $options{tls} : 1,
        error      => $options{error},
        connections => defined($options{connections}) ? $options{connections} : 1,
    };
    bless $self, $class;

    my ($cert, $key) = CERT_create(subject => { commonName => 'fake-mysql' }, CA => 1);
    $self->{fingerprint_sha256} = Net::SSLeay::X509_get_fingerprint($cert, 'sha256');
    $self->{fingerprint_sha1} = Net::SSLeay::X509_get_fingerprint($cert, 'sha1');
    $self->{cert_file} = File::Temp->new(SUFFIX => '.pem');
    print {$self->{cert_file}} PEM_cert2string($cert);
    $self->{cert_file}->flush();
    $self->{key_file} = File::Temp->new(SUFFIX => '.pem');
    print {$self->{key_file}} PEM_key2string($key);
    $self->{key_file}->flush();
    $self->{received_file} = File::Temp->new();
    CERT_free($cert);
    KEY_free($key);

    $self->{listen} = IO::Socket::INET->new(LocalAddr => '127.0.0.1', LocalPort => 0, Listen => 5, ReuseAddr => 1)
        or die "cannot listen: $!";
    $self->{port} = $self->{listen}->sockport();

    $self->{pid} = fork();
    die "cannot fork: $!" if (!defined($self->{pid}));
    if ($self->{pid} == 0) {
        $self->serve() for (1..$self->{connections});
        exit(0);
    }
    close($self->{listen});
    return $self;
}

sub port { return $_[0]->{port}; }
sub fingerprint { return $_[0]->{'fingerprint_' . ($_[1] // 'sha256')}; }

sub packet {
    my ($sequence, $payload) = @_;
    return substr(pack('V', length($payload)), 0, 3) . chr($sequence) . $payload;
}

sub serve {
    my ($self) = @_;

    my $client = $self->{listen}->accept() or return;
    if (defined($self->{error})) {
        print $client packet(0, "\xff" . pack('v', 1130) . $self->{error});
        close($client);
        return;
    }

    my $capabilities = 0x0002A20F | 0x00080000;
    $capabilities |= 0x0800 if ($self->{tls});
    print $client packet(
        0,
        "\x0a" . "5.5.5-10.11.99-MariaDB-fake\0" . pack('V', 42) . 'abcdefgh' . "\0"
            . pack('v', $capabilities & 0xffff) . "\x21" . pack('v', 2) . pack('v', $capabilities >> 16)
            . chr(21) . ("\0" x 10) . 'ijklmnopqrst' . "\0" . "mysql_native_password\0"
    );

    my $select = IO::Select->new($client);
    my $data = '';
    if (!$self->{tls}) {
        # a client that does not give up sends its authentication packet in clear
        sysread($client, $data, 4096) if ($select->can_read(2));
    } else {
        my $request = '';
        while (length($request) < 36 && $select->can_read(2)) {
            sysread($client, $request, 36 - length($request), length($request)) or last;
        }
        if (length($request) == 36
            && IO::Socket::SSL->start_SSL($client, SSL_server => 1, SSL_cert_file => $self->{cert_file}->filename,
                SSL_key_file => $self->{key_file}->filename)) {
            sysread($client, $data, 4096) if ($select->can_read(2));
        }
    }
    open(my $fh, '>>', $self->{received_file}->filename);
    print $fh $data;
    close($fh);
    close($client);
}

# What the client sent inside the TLS session, after the handshake.
sub received {
    my ($self) = @_;

    open(my $fh, '<', $self->{received_file}->filename) or return '';
    local $/;
    my $data = <$fh>;
    close($fh);
    return $data // '';
}

sub stop {
    my ($self) = @_;

    return if (!defined($self->{pid}));
    kill('TERM', $self->{pid});
    waitpid($self->{pid}, 0);
    $self->{pid} = undef;
}

sub DESTROY {
    my ($self) = @_;
    $self->stop() if (defined($self->{pid}) && $self->{pid} != 0);
}

1;
