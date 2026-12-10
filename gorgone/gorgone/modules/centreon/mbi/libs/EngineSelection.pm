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

use strict;
use warnings;

package gorgone::modules::centreon::mbi::libs::EngineSelection;

# A reporting server runs either this Perl ETL or the Java ETL engine of Centreon MBI
# (package centreon-bi-etl-engine), never both. The selection file holds one line
# engine=perl or engine=spring; without it, the Perl ETL runs.
# The Java engine and the centreon-bi-etl scripts read the same file with the same rules:
# keep this parser in step with theirs. The path is fixed in all of them.

our $FILE = '/etc/centreon-bi/etl-engine.conf';

my %ENGINES = map { $_ => 1 } qw(perl spring);

# Return perl or spring. Die on an unknown value, an unreadable file or a path that is not a
# regular file, so that neither engine runs on a wrong selection.
sub selected_engine {
    my (%options) = @_;
    my $file = defined($options{file}) ? $options{file} : $FILE;

    return 'perl' if (!-e $file);
    # open() succeeds on a directory and the read then returns nothing: refuse it explicitly.
    die "cannot read $file: not a regular file\n" if (!-f $file);

    open(my $fh, '<', $file) or die "cannot read $file: $!\n";
    my $engine = 'perl';
    while (my $line = <$fh>) {
        # A UTF-8 byte order mark, added by some editors, would hide the first key: drop it, as the
        # other parsers do.
        $line =~ s/^\xEF\xBB\xBF// if ($. == 1);
        next if ($line =~ /^\s*(#|$)/);
        my ($key, $value) = $line =~ /^\s*([^=]+?)\s*=\s*(.*?)\s*$/;
        next if (!defined($key) || $key ne 'engine');
        die "invalid engine '$value' in $file: expected perl or spring\n" if (!$ENGINES{$value});
        $engine = $value;
    }
    close($fh);

    return $engine;
}

# Die unless the Perl ETL is selected. prefix names the caller in the message, refused what it
# refuses (a run, a step).
sub check_perl_selected {
    my (%options) = @_;

    my $engine = selected_engine();
    die "$options{prefix} the Java ETL engine is selected in $FILE (engine=$engine): $options{refused} refused\n"
        if ($engine ne 'perl');
}

1;
