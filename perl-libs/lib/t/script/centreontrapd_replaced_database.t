#!/usr/bin/perl
use strict;
use warnings;

use Test2::V0;
use DBI;
use FindBin;
use File::Temp qw(tempdir);
use lib "$FindBin::Bin/../../";
use centreon::common::db;
use centreon::common::logger;
use centreon::script::centreontrapd;
use centreon::trapd::lib;

my $directory = tempdir(CLEANUP => 1);
my $database = "$directory/centreontrapd.sdb";
my %queries;

sub write_database {
    my ($file, @oids) = @_;

    my $dbh = DBI->connect("DBI:SQLite:dbname=$file", '', '', { RaiseError => 1 });
    $dbh->do('CREATE TABLE IF NOT EXISTS traps (traps_id INTEGER PRIMARY KEY, traps_oid TEXT, traps_mode TEXT)');
    $dbh->do('INSERT INTO traps (traps_oid, traps_mode) VALUES (?, 0)', undef, $_) foreach (@oids);
    $dbh->disconnect();
}

sub new_trapd {
    my $logger = centreon::common::logger->new();
    $logger->severity('fatal');

    my $self = centreon::script::centreontrapd->new();
    $self->{logger} = $logger;
    $self->{centreontrapd_config} = { %{$self->{centreontrapd_default_config}} };
    $self->{cdb} = centreon::common::db->new(db => "dbname=$database", type => 'SQLite', logger => $logger);
    # As when the daemon starts.
    $self->remember_database_file();
    return $self;
}

# What the daemon does with each trap.
sub is_known {
    my ($self, $oid) = @_;

    $self->reopen_replaced_database();
    my ($known) = centreon::trapd::lib::check_known_trap(
        logger => $self->{logger},
        config => $self->{centreontrapd_config},
        trap_data => { var => [] },
        oid2verif => $oid,
        cdb => $self->{cdb},
        last_cache_time => \$self->{last_cache_time},
        oids_cache => \$self->{oids_cache}
    );
    return $known;
}

my $db_mock = mock 'centreon::common::db' => (around => [
    connect => sub { my $connect = shift; $queries{connect}++; return $connect->(@_); }
]);
my $lib_mock = mock 'centreon::trapd::lib' => (override => [ display_unknown_traps => sub { } ]);

write_database($database, '.1.1');
my $trapd = new_trapd();

subtest('database not replaced' => sub {
    is(is_known($trapd, '.1.1'), 1, 'trap known');
    is(is_known($trapd, '.1.2'), 0, 'other trap unknown');
    is($queries{connect}, 1, 'connected once');
});

subtest('database replaced' => sub {
    write_database("$directory/new.sdb", '.1.2');
    rename("$directory/new.sdb", $database) or die "cannot rename: $!";

    is(is_known($trapd, '.1.2'), 1, 'trap of the new database known');
    is(is_known($trapd, '.1.1'), 0, 'removed trap unknown');
    is($queries{connect}, 2, 'connected again only once');
});

subtest('database replaced, then daemon reloaded' => sub {
    write_database("$directory/new.sdb", '.1.2', '.1.3');
    rename("$directory/new.sdb", $database) or die "cannot rename: $!";
    my $misc_mock = mock 'centreon::common::misc' => (override => [ reload_db_config => sub { } ]);
    my $trapd_mock = mock 'centreon::script::centreontrapd' => (override => [
        reload_config => sub { }, set_signal_handlers => sub { }
    ]);
    my $modules_mock = mock 'centreon::trapd::lib' => (override => [ init_modules => sub { } ]);
    my $logger_mock = mock 'centreon::common::logger' => (override => [ redirect_output => sub { } ]);
    local $SIG{__DIE__};
    $queries{connect} = 0;
    $trapd->reload();
    is($queries{connect}, 1, 'connected again only once');

    my @stat = stat($database);
    is($trapd->{database_id}, "$stat[0]:$stat[1]", 'opened file remembered');
    $queries{connect} = 0;
    is(is_known($trapd, '.1.3'), 1, 'trap of the new database known');
    is($queries{connect}, 0, 'not connected again after the reload');
});

subtest('database missing' => sub {
    rename($database, "$directory/kept.sdb") or die "cannot rename: $!";
    # Or the list of known traps would be enough.
    $trapd->{last_cache_time} = undef;
    is(is_known($trapd, '.1.2'), 1, 'previous database still used');
    ok(!-e $database, 'no empty database created');
});

subtest('MySQL database' => sub {
    write_database($database, '.1.4');
    $queries{connect} = 0;
    $trapd->{cdb} = centreon::common::db->new(db => "dbname=$database", type => 'mysql', logger => $trapd->{logger});
    $trapd->reopen_replaced_database();
    is($queries{connect}, 0, 'not connected again');
});

done_testing();
