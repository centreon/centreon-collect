# 
# Copyright 2019 Centreon (http://www.centreon.com/)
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

package gorgone::class::db;

use strict;
use warnings;
use DBI;
use File::Temp;
use gorgone::class::mysqltls;

BEGIN {
    if (-f "/etc/redhat-release" && open(my $fic, "/etc/redhat-release")) {
        # Disable Hooks::EndOfScope::XS module on Alma10 MON-196549
        $ENV{B_HOOKS_ENDOFSCOPE_IMPLEMENTATION} = 'PP' if <$fic> =~ /release 10/;
        close($fic);
    }
}

sub new {
    my ($class, %options) = @_;
    my %defaults = (
       logger => undef,
       db => undef,
       dsn => undef,
       host => "localhost",
       user => undef,
       password => undef,
       port => 3306,
       force => 0,
       type => "mysql"
    );
    my $self = {%defaults, %options};
    $self->{type} = 'mysql' if (!defined($self->{type}));
    
    # strip double-quotes
    if (defined($self->{dsn})) {
        $self->{dsn} =~ s/^\s*"//;
        $self->{dsn} =~ s/"\s*$//;
    }

    $self->{die} = defined($options{die}) ? 1 : 0;
    $self->{instance} = undef;
    $self->{in_transaction} = 0;
    bless $self, $class;
    return $self;
}

# Getter/Setter DB name
sub type {
    my $self = shift;
    if (@_) {
        $self->{type} = shift;
    }
    return $self->{type};
}

sub getInstance {
	my ($self) = @_;

	return $self->{instance};
}

# Getter/Setter DB name
sub db {
    my $self = shift;
    if (@_) {
        $self->{db} = shift;
    }
    return $self->{db};
}

sub sameParams {
    my ($self, %options) = @_;

    my $params = '';
    if (defined($self->{dsn})) {
        $params = $self->{dsn};
    } else {
       $params = $self->{host} . ':' . $self->{port} . ':' . $self->{db};
    }
    $params .= ':' . $self->{user} . ':' . $self->{password};

    my $paramsNew = '';
    if (defined($options{dsn})) {
        $paramsNew = $options{dsn};
    } else {
       $paramsNew = $options{host} . ':' . $options{port} . ':' . $options{db};
    }
    $params .= ':' . $options{user} . ':' . $options{password};

    return ($paramsNew eq $params) ? 1 : 0;
}

# Getter/Setter DB host
sub host {
    my $self = shift;
    if (@_) {
        $self->{host} = shift;
    }
    return $self->{host};
}

# Getter/Setter DB port
sub port {
    my $self = shift;
    if (@_) {
        $self->{port} = shift;
    }
    return $self->{port};
}

# Getter/Setter DB user
sub user {
    my $self = shift;
    if (@_) {
        $self->{user} = shift;
    }
    return $self->{user};
}

# Getter/Setter DB force
#     force 2 should'nt be used with transaction
sub force {
    my $self = shift;
    if (@_) {
        $self->{force} = shift;
    }
    return $self->{force};
}

# Getter/Setter DB password
sub password {
    my $self = shift;
    if (@_) {
        $self->{password} = shift;
    }
    return $self->{password};
}

sub last_insert_id {
    my $self = shift;
    return $self->{instance}->last_insert_id(undef, undef, undef, undef);
}

sub set_inactive_destroy {
    my $self = shift;

    if (defined($self->{instance})) {
        $self->{instance}->{InactiveDestroy} = 1;
    }
}

sub start_transaction {
    my $self = shift;

    if ($self->{in_transaction}) {
        $self->error('starting a transaction while already in a transaction', 'begin work');
        return -1;
    }

    my $status;
    if (!defined($self->{instance})) {
        $status = $self->connect();
        return -1 if ($status == -1);
    }

    $status = $self->{instance}->begin_work();
    if (!$status) {
        $self->error($self->{instance}->errstr, 'begin work');
        return -1;
    }
    $self->{in_transaction} = 1;

    return 0;
}

sub transaction_cleanup {
    my $self = shift;

    $self->{in_transaction} = 0;
    $self->{instance}->{AutoCommit} = 1 if (defined($self->{instance}));

    return 0;
}

sub commit {
    my ($self) = @_;

    if (!$self->{in_transaction}) {
        $self->error('commit outside of a transaction', 'commit');
        return 0;
    }

    if (!defined($self->{instance})) {
        $self->{logger}->writeLogWarning("Database connection is not defined, please check configuration and database health.");
        $self->transaction_cleanup();
        return -1;
    }

    my $status = $self->{instance}->commit();

    if (!$status) {
        # Note that the call to error() does a rollback, which is what we want
        # in case of failure
        # https://stackoverflow.com/questions/24316603/why-should-i-rollback-after-failed-commit
        $self->error($self->{instance}->errstr, 'commit');
        return -1;
    }

    $self->transaction_cleanup();

    return 0;
}

sub rollback {
    my ($self) = @_;

    if (!$self->{in_transaction}) {
        $self->error('rollback outside of a transaction', 'rollback');
        return;
    }

    $self->{instance}->rollback() if (defined($self->{instance}));
    $self->transaction_cleanup();
}

sub kill {
    my $self = shift;

    if (defined($self->{instance})) {
        $self->{logger}->writeLogInfo("KILL QUERY\n");
        my $rv = $self->{instance}->do("KILL QUERY " . $self->{instance}->{'mysql_thread_id'});
        if (!$rv) {
            my ($package, $filename, $line) = caller;
            $self->{logger}->writeLogError("MySQL error : " . $self->{instance}->errstr . " (caller: $package:$filename:$line)");
        }
    }
}

# MySQL client library DBD::mysql is built against: 'mariadb' (MariaDB Connector/C, Debian) or
# 'mysql' (libmysqlclient, EL). DBD::mysql 4.x cannot tell it before a connection, so look at the
# library loaded in the process.
sub mysql_client_library {
    my ($self) = @_;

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
sub parse_mysql_dsn {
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
sub parse_mysql_host {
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
# Returns (0, dsn to use) or (-1, error).
sub tls_dsn {
    my ($self, %options) = @_;

    my ($dsn) = $options{dsn} =~ /^mysql:(.*)$/i;
    return (0, $options{dsn}) if (!defined($dsn));
    my %attributes = %{parse_mysql_dsn($dsn)};
    return (0, $options{dsn})
        if (!$attributes{mysql_ssl} || $attributes{mysql_ssl_verify_server_cert} || $attributes{mysql_ssl_optional});

    my $library = $self->mysql_client_library();
    return (0, $options{dsn}) if (defined($library) && $library eq 'mysql');
    return (-1, 'cannot find the MySQL client library used by DBD::mysql') if (!defined($library));

    # Unix socket (no host or localhost): DBD::mysql 4.055 enforces TLS without verifying the certificate by itself
    my ($host, $port) = defined($attributes{host}) && $attributes{host} ne '' ? parse_mysql_host($attributes{host}) : ('');
    return (-1, "cannot read the host of the DSN '$attributes{host}'") if (!defined($host));
    return (0, $options{dsn}) if ($host eq '' || $host eq 'localhost' || defined($attributes{mysql_socket}));
    $port = $attributes{port} if (defined($attributes{port}) && $attributes{port} ne '');
    $attributes{host} = $host;
    $attributes{port} = $port if (defined($port));

    my ($status, $fingerprint) = gorgone::class::mysqltls::get_server_fingerprint(
        host => $host,
        port => $port,
        timeout => $attributes{mysql_connect_timeout}
    );
    return (-1, $fingerprint) if ($status == -1);

    if (defined($attributes{mysql_read_default_file}) || defined($attributes{mysql_read_default_group})) {
        return (-1, 'mysql_read_default_file and mysql_read_default_group cannot be used with TLS without certificate verification');
    }

    # The option file stays while the connection is used, DBD::mysql reads it again if it reconnects.
    $self->{tls_option_file} = File::Temp->new(TEMPLATE => 'gorgone-db-tls-XXXXXX', TMPDIR => 1);
    my $content = "[gorgone]\ntls-fp=$fingerprint\n";
    $content .= "ssl-cert=$attributes{mysql_ssl_client_cert}\n" if (defined($attributes{mysql_ssl_client_cert}));
    $content .= "ssl-key=$attributes{mysql_ssl_client_key}\n" if (defined($attributes{mysql_ssl_client_key}));
    $content .= "ssl-cipher=$attributes{mysql_ssl_cipher}\n" if (defined($attributes{mysql_ssl_cipher}));
    print {$self->{tls_option_file}} $content;
    $self->{tls_option_file}->flush();

    # DBD::mysql only uses the mysql_ssl* attributes with mysql_ssl=1, which must not be set here
    $attributes{host} = '[' . $host . ']' if ($host =~ /:/);
    my @dsn = map { "$_=$attributes{$_}" } grep { !/^mysql_ssl/ } sort keys %attributes;
    push @dsn, 'mysql_read_default_file=' . $self->{tls_option_file}->filename, 'mysql_read_default_group=gorgone';
    return (0, 'mysql:' . join(';', @dsn));
}

# Connection initializer
sub connect() {
    my $self = shift;
    my ($status, $count) = (0, 0);

    $self->{in_transaction} = 0;

    while (1) {
        my $error;
        $self->{port} = 3306 if (!defined($self->{port}) && $self->{type} eq 'mysql');
        if (defined($self->{dsn})) {
            my ($tls_status, $dsn) = $self->tls_dsn(dsn => $self->{dsn});
            if ($tls_status == -1) {
                $self->{instance} = undef;
                $error = $dsn;
            } else {
                $self->{instance} = DBI->connect(
                    "DBI:".$dsn, $self->{user}, $self->{password},
                    {
                        RaiseError => 0,
                        PrintError => 0,
                        AutoCommit => 1,
                        mysql_enable_utf8 => 1
                    }
                );
            }
        } elsif ($self->{type} =~ /SQLite/i) {
            $self->{instance} = DBI->connect(
                "DBI:".$self->{type} 
                    .":".$self->{db},
                $self->{user},
                $self->{password},
                { RaiseError => 0, PrintError => 0, AutoCommit => 1, sqlite_unicode => 1 }
            );
        } else {
            $self->{instance} = DBI->connect(
                "DBI:".$self->{type} 
                    .":".$self->{db}
                    .":".$self->{host}
                    .":".$self->{port},
                $self->{user},
                $self->{password},
                {
                    RaiseError => 0,
                    PrintError => 0,
                    AutoCommit => 1,
                    mysql_enable_utf8 => 1
                }
            );
        }
        if (defined($self->{instance})) {
            last;
        }

        $error = $DBI::errstr if (!defined($error));
        my ($package, $filename, $line) = caller;
        $self->{logger}->writeLogError("MySQL error : cannot connect to database '" . 
            (defined($self->{db}) ? $self->{db} : $self->{dsn}) . "': " . $error . " (caller: $package:$filename:$line) (try: $count)"
        );
        if ($self->{force} == 0 || ($self->{force} == 2 && $count == 1)) {
            $self->{lastError} = "MySQL error : cannot connect to database '" . 
                (defined($self->{db}) ? $self->{db} : $self->{dsn}) . "': " . $error;
            $status = -1;
            last;
        }
        sleep(1);
        $count++;
    }

    return $status;
}

# Destroy connection
sub disconnect {
    my $self = shift;
    my $instance = $self->{instance};
    if (defined($instance)) {
        $instance->disconnect;
        $self->{instance} = undef;
    }
}

sub do {
    my ($self, $query) = @_;

    if (!defined($self->{instance})) {
        if ($self->connect() == -1) {
            $self->{logger}->writeLogError("Cannot connect to database");
            return -1;
        }
    }
    my $numrows = $self->{instance}->do($query);
    die $self->{instance}->errstr if !defined $numrows;
    return $numrows;
}

sub error {
    my ($self, $error, $query, %options) = @_;
    my ($package, $filename, $line) = caller 1;

    %options = () if (ref(\%options) ne 'HASH');

    chomp($query);
    $self->{lastError} = "SQL error: $error (caller: $package:$filename:$line)
Query: $query
";
    unless ($options{no_error_log}) {
        $self->{logger}->writeLogError($error);
    }
    if ($self->{in_transaction} == 1) {
        $self->rollback();
    }
    $self->disconnect();
    $self->{instance} = undef;
}

sub prepare {
    my ($self, $query) = @_;

    return $self->query({ query => $query, prepare_only => 1 });
}

sub query {
    my ($self) = shift;
    my ($status, $count) = (0, -1);
    my $statement_handle;
    my %error_options = ();

    $error_options{no_error_log} = 1 if ($_[0]->{no_error_log});

    while (1) {
        if (!defined($self->{instance})) {
            $status = $self->connect();
            if ($status == -1) {
                last;
            }
        }

        $count++;
        $statement_handle = $self->{instance}->prepare($_[0]->{query});
        if (!defined($statement_handle)) {
            $self->error($self->{instance}->errstr, $_[0]->{query}, %error_options);
            $status = -1;
            last if ($self->{force} == 0 || ($self->{force} == 2 && $count == 1));
            sleep(1);
            next;
        }

        if (defined($_[0]->{prepare_only})) {
            return $statement_handle if ($self->{die} == 1);
            return ($status, $statement_handle);
        }

        my $rv;
        if (defined($_[0]->{bind_values}) && scalar(@{$_[0]->{bind_values}}) > 0) {
            $rv = $statement_handle->execute(@{$_[0]->{bind_values}});
        } else {
            $rv = $statement_handle->execute();
        }
        if (!$rv) {
            $self->error($statement_handle->errstr, $_[0]->{query}, %error_options);
            $status = -1;
            last if ($self->{force} == 0 || ($self->{force} == 2 && $count == 1));
            sleep(1);
            next;
        }

        last;
    }

    if ($self->{die} == 1) {
        die $self->{lastError} if ($status == -1);
        return $statement_handle;
    }

    return ($status, $statement_handle);
}

1;
