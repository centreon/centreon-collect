#!/usr/bin/perl
use strict;
use warnings;
use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use FindBin;
use lib "$FindBin::Bin/../../../../../../";
use gorgone::standard::constants qw(:all);
use gorgone::modules::centreon::mbi::etlworkers::class;

package TestLogger;
sub new { bless { errors => [] }, shift }
sub writeLogDebug {}
sub writeLogError { push @{$_[0]->{errors}}, $_[1] }
package main;

# Run one import step with the given selected engine: return the worker, the steps that ran and
# what the worker sent back to the scheduler.
sub run_import_step_with_engine {
    my (%options) = @_;

    my (@ran, @sent);
    my $class = mock 'gorgone::modules::centreon::mbi::etlworkers::class' => (
        override => [
            db_connections => sub {},
            send_log => sub { my ($self, %o) = @_; push @sent, { code => $o{code}, messages => $o{data}->{messages} }; }
        ]
    );
    my $import = mock 'gorgone::modules::centreon::mbi::etlworkers::import::main' => (
        override => [ sql => sub { push @ran, 'import'; } ]
    );
    my $selection = mock 'gorgone::modules::centreon::mbi::libs::EngineSelection' => (
        override => [ selected_engine => $options{selected_engine} ]
    );

    my $worker = bless({ logger => TestLogger->new() }, 'gorgone::modules::centreon::mbi::etlworkers::class');
    $worker->action_centreonmbietlworkersimport(token => 'tok', data => { content => { params => { type => 1 } } });

    return ($worker, \@ran, \@sent);
}

sub test_step_refused_when_java_engine_selected {
    my ($worker, $ran, $sent) = run_import_step_with_engine(selected_engine => sub { return 'spring'; });

    my $refusal = '[WORKER] the Java ETL engine is selected in /etc/centreon-bi/etl-engine.conf (engine=spring): step refused';
    is(scalar(@$ran), 0, 'the step should not run once the Java ETL engine is selected.');
    is(scalar(@$sent), 1, 'one answer should be sent to the scheduler.');
    is($sent->[0]->{code}, GORGONE_ACTION_FINISH_KO, 'the step should fail, so that the scheduler stops the run.');
    like($sent->[0]->{messages}, [ [ 'E', qr/^\Q$refusal\E/ ] ], 'the scheduler should get the reason.');
    is($worker->{logger}->{errors}, [ "[mbi-etlworkers] $refusal" ], 'the refusal should be written to the gorgone log.');
}

sub test_step_refused_when_selection_is_wrong {
    my ($worker, $ran, $sent) = run_import_step_with_engine(
        selected_engine => sub { die "invalid engine 'java' in /etc/centreon-bi/etl-engine.conf: expected perl or spring\n"; }
    );

    is(scalar(@$ran), 0, 'the step should not run on a wrong selection file.');
    is($sent->[0]->{code}, GORGONE_ACTION_FINISH_KO, 'the step should fail on a wrong selection file.');
}

sub test_step_runs_when_perl_engine_selected {
    my ($worker, $ran, $sent) = run_import_step_with_engine(selected_engine => sub { return 'perl'; });

    is($ran, [ 'import' ], 'the step should run when the Perl ETL is selected.');
    is($sent->[0]->{code}, GORGONE_ACTION_FINISH_OK, 'the step should succeed.');
    is($worker->{logger}->{errors}, [], 'nothing should be logged as an error.');
}

sub main {
    test_step_refused_when_java_engine_selected();
    test_step_refused_when_selection_is_wrong();
    test_step_runs_when_perl_engine_selected();
    done_testing();
}

main;
