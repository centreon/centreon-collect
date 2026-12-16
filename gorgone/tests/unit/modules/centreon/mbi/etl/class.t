#!/usr/bin/perl
use strict;
use warnings;
use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use Test2::Tools::Compare qw{is like match};
use File::Temp qw(tempfile);
use FindBin;
use lib "$FindBin::Bin/../../../../../../";
use gorgone::modules::centreon::mbi::etl::class;

package TestLogger;
sub new { bless { errors => [] }, shift }
sub writeLogDebug {}
sub writeLogError { push @{$_[0]->{errors}}, $_[1] }
package main;

sub write_profile_xml {
    my ($oda_url_centreon, $oda_url_censtorage) = @_;
    my ($fh, $filename) = tempfile(SUFFIX => '.xml', UNLINK => 1);
    print $fh <<"XML";
<?xml version="1.0" encoding="UTF-8"?>
<DataTools.ServerProfiles>
  <profile autoconnect="No" name="Centreon" providerID="org.eclipse.birt.report.data.oda.jdbc">
    <baseproperties>
      <property name="odaURL" value="$oda_url_centreon"/>
      <property name="odaUser" value="centreonbi"/>
      <property name="odaPassword" value="centreonbi"/>
    </baseproperties>
  </profile>
  <profile autoconnect="No" name="Censtorage" providerID="org.eclipse.birt.report.data.oda.jdbc">
    <baseproperties>
      <property name="odaURL" value="$oda_url_censtorage"/>
      <property name="odaUser" value="centreonbi"/>
      <property name="odaPassword" value="centreonbi"/>
    </baseproperties>
  </profile>
</DataTools.ServerProfiles>
XML
    close $fh;
    return $filename;
}

sub test_missing_file {
    eval {
        gorgone::modules::centreon::mbi::etl::class::db_parse_xml(
            undef, file => 'FileThatDoesNotExist.xml'
        );
    };
    if ($@) {
        like($@, qr/FileThatDoesNotExist.xml/, 'FileThatDoesNotExist.xml does not exist');
    } else {
        fail('FileThatDoesNotExist.xml should not exist and send an error.');
    }
}

sub test_db_parse_xml {
    my @cases = (
        {
            name        => 'plain URL without query params',
            url         => 'jdbc:mariadb://db:3306/centreon',
            storage_url => 'jdbc:mariadb://db:3306/centreon_storage',
            host        => 'db',
            port        => '3306',
            db          => 'centreon',
            storage_db  => 'centreon_storage',
        },
        {
            name        => 'URL with autoReconnect only (legacy default)',
            url         => 'jdbc:mariadb://db:3306/centreon?autoReconnect=true',
            storage_url => 'jdbc:mariadb://db:3306/centreon_storage?autoReconnect=true',
            host        => 'db',
            port        => '3306',
            db          => 'centreon',
            storage_db  => 'centreon_storage',
        },
        {
            name        => 'URL with sslMode only',
            url         => 'jdbc:mariadb://db:3306/centreon?sslMode=trust',
            storage_url => 'jdbc:mariadb://db:3306/centreon_storage?sslMode=trust',
            host        => 'db',
            port        => '3306',
            db          => 'centreon',
            storage_db  => 'centreon_storage',
        },
        {
            name        => 'URL with autoReconnect and sslMode (centreon-mbi 26.05 production case)',
            url         => 'jdbc:mariadb://db:3306/centreon?autoReconnect=true&amp;sslMode=trust',
            storage_url => 'jdbc:mariadb://db:3306/centreon_storage?autoReconnect=true&amp;sslMode=trust',
            host        => 'db',
            port        => '3306',
            db          => 'centreon',
            storage_db  => 'centreon_storage',
        },
        {
            name        => 'URL with params in reverse order',
            url         => 'jdbc:mariadb://db:3306/centreon?sslMode=trust&amp;autoReconnect=true',
            storage_url => 'jdbc:mariadb://db:3306/centreon_storage?sslMode=trust&amp;autoReconnect=true',
            host        => 'db',
            port        => '3306',
            db          => 'centreon',
            storage_db  => 'centreon_storage',
        },
        {
            name        => 'MySQL connector URL (legacy migration source)',
            url         => 'jdbc:mysql://db:3306/centreon?autoReconnect=true',
            storage_url => 'jdbc:mysql://db:3306/centreon_storage?autoReconnect=true',
            host        => 'db',
            port        => '3306',
            db          => 'centreon',
            storage_db  => 'centreon_storage',
        },
    );

    for my $case (@cases) {
        my $file = write_profile_xml($case->{url}, $case->{storage_url});
        my $dbcon = gorgone::modules::centreon::mbi::etl::class::db_parse_xml(
            undef, file => $file
        );
        is($dbcon->{centreon}->{db}, $case->{db},
            "$case->{name}: centreon db name has no query params");
        is($dbcon->{centreon}->{host}, $case->{host},
            "$case->{name}: centreon host extracted correctly");
        is($dbcon->{centreon}->{port}, $case->{port},
            "$case->{name}: centreon port extracted correctly");
        is($dbcon->{centstorage}->{db}, $case->{storage_db},
            "$case->{name}: centstorage db name has no query params");
    }
}


# The scheduler builds the worker payload from an explicit list of keys, so a key added to an
# action is silently dropped unless it is listed there as well.
sub test_watch_etl_import_forwards_action_keys {
    my @dispatched;
    my $mock = mock 'gorgone::modules::centreon::mbi::etl::class' => (
        override => [
            check_stopped_ko => sub { return 1; },
            execute_action => sub { my ($self, %options) = @_; push @dispatched, \%options; }
        ]
    );

    my $etl = bless(
        {
            logger => TestLogger->new(),
            run => {
                schedule => {
                    import => {
                        substeps_executed => 0,
                        substeps_execute => 0,
                        substeps_total => 2,
                        actions => [
                            {
                                type => 1, db => 'centstorage', continue_on_error => 1, actions => [],
                                sql => [ ['[COLLATION] convert table [mod_bi_hostgroups]', 'ALTER TABLE `mod_bi_hostgroups`'] ]
                            },
                            {
                                type => 1, db => 'centstorage', actions => [],
                                sql => [ ['[CREATE] add table [mod_bi_hosts]', 'CREATE TABLE `mod_bi_hosts`'] ]
                            }
                        ]
                    }
                }
            }
        },
        'gorgone::modules::centreon::mbi::etl::class'
    );

    $etl->watch_etl_import();

    is(scalar(@dispatched), 2, 'every pending action should be dispatched to a worker.');
    is(
        $dispatched[0]->{params}->{continue_on_error},
        1,
        'an action declared as opportunistic should carry continue_on_error to the worker.'
    );
    is(
        $dispatched[0]->{params}->{sql},
        $etl->{run}->{schedule}->{import}->{actions}->[0]->{sql},
        'the statements of the action should be forwarded as they are.'
    );
    is(
        $dispatched[1]->{params}->{continue_on_error},
        undef,
        'an action that does not declare it should leave continue_on_error unset.'
    );
}

# Every run request (HTTP, direct call, relay from another gorgone) goes through this action: when
# the Java ETL engine is selected, it must be refused before anything is scheduled.
sub run_etl_with_engine {
    my (%options) = @_;

    my (@refusals, @checked);
    my $class = mock 'gorgone::modules::centreon::mbi::etl::class' => (
        override => [
            runko => sub { my ($self, %o) = @_; push @refusals, $o{msg}; return 1; },
            check_basic_options => sub { push @checked, 1; die "stop after the checks\n"; }
        ]
    );
    my $selection = mock 'gorgone::modules::centreon::mbi::libs::EngineSelection' => (
        override => [ selected_engine => $options{selected_engine} ]
    );

    my $etl = bless(
        { logger => TestLogger->new(), run => { status => 0 } },
        'gorgone::modules::centreon::mbi::etl::class'
    );
    $etl->action_centreonmbietlrun(token => 'tok', data => { content => {} });

    return ($etl, \@refusals, \@checked);
}

sub test_run_refused_when_java_engine_selected {
    my ($etl, $refusals, $checked) = run_etl_with_engine(selected_engine => sub { return 'spring'; });

    is(
        $refusals,
        [ "[SCHEDULER] the Java ETL engine is selected in /etc/centreon-bi/etl-engine.conf (engine=spring): run refused\n" ],
        'the run should be refused with the selected engine and the file to change.'
    );
    is(scalar(@$checked), 0, 'nothing should be checked or scheduled once the run is refused.');
    is($etl->{run}, { status => 0 }, 'the scheduler should be ready for the next request.');
    is(
        $etl->{logger}->{errors},
        [ '[mbi-etl] [SCHEDULER] the Java ETL engine is selected in /etc/centreon-bi/etl-engine.conf (engine=spring): run refused' ],
        'the refusal should be written to the gorgone log too.'
    );
}

sub test_run_refused_when_selection_is_wrong {
    my ($etl, $refusals, $checked) = run_etl_with_engine(
        selected_engine => sub { die "invalid engine 'java' in /etc/centreon-bi/etl-engine.conf: expected perl or spring\n"; }
    );

    is(
        $refusals,
        [ "invalid engine 'java' in /etc/centreon-bi/etl-engine.conf: expected perl or spring\n" ],
        'a wrong selection file should refuse the run with its reason.'
    );
    is(scalar(@$checked), 0, 'nothing should be checked or scheduled on a wrong selection file.');
    is(
        $etl->{logger}->{errors},
        [ "[mbi-etl] invalid engine 'java' in /etc/centreon-bi/etl-engine.conf: expected perl or spring" ],
        'the reason should be written to the gorgone log too.'
    );
}

sub test_run_goes_on_when_perl_engine_selected {
    my ($etl, $refusals, $checked) = run_etl_with_engine(selected_engine => sub { return 'perl'; });

    is(scalar(@$checked), 1, 'the run should go on to the option checks.');
    is($refusals, [ "stop after the checks\n" ], 'no selection refusal should be sent.');
}

sub main {
    test_missing_file();
    test_db_parse_xml();
    test_watch_etl_import_forwards_action_keys();
    test_run_refused_when_java_engine_selected();
    test_run_refused_when_selection_is_wrong();
    test_run_goes_on_when_perl_engine_selected();
    done_testing();
}

main;
