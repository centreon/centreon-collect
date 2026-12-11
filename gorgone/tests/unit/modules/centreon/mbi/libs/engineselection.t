#!/usr/bin/perl

use strict;
use warnings;

use Test2::V0;
use Test2::Plugin::NoWarnings echo => 1;
use File::Temp qw(tempdir);
use FindBin;
use lib "$FindBin::Bin/../../../../../../";
use gorgone::modules::centreon::mbi::libs::EngineSelection;

my $DIR = tempdir(CLEANUP => 1);

# Write the given content to a new selection file and return its path.
sub selection_file {
    my ($name, $content) = @_;

    my $file = "$DIR/$name";
    open(my $fh, '>', $file) or die "cannot write $file: $!";
    print $fh $content;
    close($fh);
    return $file;
}

sub selected {
    my ($file) = @_;

    return gorgone::modules::centreon::mbi::libs::EngineSelection::selected_engine(file => $file);
}

sub test_default_path {
    is(
        $gorgone::modules::centreon::mbi::libs::EngineSelection::FILE,
        '/etc/centreon-bi/etl-engine.conf',
        'the path should be the one the Java engine and the centreon-bi-etl scripts read.'
    );
}

sub test_perl_by_default {
    is(selected("$DIR/missing.conf"), 'perl', 'without the file, the Perl ETL should run.');
    is(selected(selection_file('empty.conf', '')), 'perl', 'an empty file should select the Perl ETL.');
    is(
        selected(selection_file('other-keys.conf', "# engine=spring\n\nfoo=bar\n")),
        'perl',
        'comments, blank lines and other keys should be ignored.'
    );
}

sub test_values {
    is(selected(selection_file('perl.conf', "engine=perl\n")), 'perl', 'engine=perl should select the Perl ETL.');
    is(selected(selection_file('spring.conf', "engine=spring\n")), 'spring', 'engine=spring should select the Java ETL.');
    is(
        selected(selection_file('spaces.conf', "  engine = spring  \n")),
        'spring',
        'spaces around the key and the value should be ignored.'
    );
    is(
        selected(selection_file('last.conf', "engine=spring\nengine=perl\n")),
        'perl',
        'the last engine line should win.'
    );
    # "\xe9" is printed as the single byte 0xE9: "sélection" saved as Latin-1, not valid UTF-8.
    is(
        selected(selection_file('latin1.conf', "# s\xe9lection\nengine=spring\n")),
        'spring',
        'a comment that is not UTF-8 should be ignored.'
    );
    is(
        selected(selection_file('bom.conf', "\xEF\xBB\xBFengine=spring\n")),
        'spring',
        'a leading UTF-8 byte order mark should be ignored.'
    );
}

sub test_refusals {
    like(
        dies { selected(selection_file('case.conf', "engine=Spring\n")) },
        qr/^invalid engine 'Spring' in \Q$DIR\E\/case\.conf: expected perl or spring$/,
        'the value should be case sensitive.'
    );
    like(
        dies { selected(selection_file('unknown.conf', "engine=java\n")) },
        qr/^invalid engine 'java'/,
        'an unknown value should be refused.'
    );
    like(
        dies { selected(selection_file('blank.conf', "engine=\n")) },
        qr/^invalid engine ''/,
        'an empty value should be refused.'
    );
    like(
        dies { selected($DIR) },
        qr/^cannot read \Q$DIR\E: not a regular file$/,
        'a directory should be refused, not read as an empty file.'
    );
}

sub test_check_perl_selected {
    my $engine = 'perl';
    my $selection = mock 'gorgone::modules::centreon::mbi::libs::EngineSelection' => (
        override => [ selected_engine => sub { return $engine; } ]
    );

    ok(
        lives { gorgone::modules::centreon::mbi::libs::EngineSelection::check_perl_selected(prefix => '[TEST]', refused => 'step') },
        'nothing should be refused when the Perl ETL is selected.'
    );

    $engine = 'spring';
    is(
        dies { gorgone::modules::centreon::mbi::libs::EngineSelection::check_perl_selected(prefix => '[TEST]', refused => 'step') },
        "[TEST] the Java ETL engine is selected in /etc/centreon-bi/etl-engine.conf (engine=spring): step refused\n",
        'the refusal should name the caller, the file to change and what is refused.'
    );
}

sub main {
    test_default_path();
    test_perl_by_default();
    test_values();
    test_refusals();
    test_check_perl_selected();
    done_testing();
}

main;
