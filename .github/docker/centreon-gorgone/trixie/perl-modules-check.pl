#!/usr/bin/perl
# Build-time check: require every .pm shipped under the given library roots
# (e.g. /usr/share/perl5/gorgone and /usr/share/perl5/centreon/common) so a
# Perl dependency missing from the apt list fails the image build instead of
# a module failing at runtime.
#
# Usage: perl-modules-check.pl <exclude-file> <lib-root> <dir>...
#   <lib-root>     @INC root the files are required relative to (/usr/share/perl5)
#   <dir>          directories under <lib-root> to scan
#   <exclude-file> one path (relative to <lib-root>) per line, `# reason` comments
# Fails if a non-excluded file does not load, or if an excluded file now loads
# (stale exclusion).

use strict;
use warnings;
use File::Find;

my ($exclude_file, $root, @dirs) = @ARGV;
die "usage: $0 <exclude-file> <lib-root> <dir>...\n" if (!defined($root) || !@dirs);

my %excluded;
open(my $fh, '<', $exclude_file) or die "cannot open $exclude_file: $!\n";
while (my $line = <$fh>) {
    $line =~ s/#.*//;
    $line =~ s/^\s+|\s+$//g;
    next if ($line eq '');
    $excluded{$line} = 1;
}
close($fh);

my @files;
foreach my $dir (@dirs) {
    die "ERROR: scan directory $root/$dir does not exist\n" if (!-d "$root/$dir");
    my $before = scalar(@files);
    find({ no_chdir => 1, wanted => sub {
        return if ($File::Find::name !~ /\.pm$/ || !-f $File::Find::name);
        my $rel = $File::Find::name;
        $rel =~ s{^\Q$root\E/}{};
        push @files, $rel;
    } }, "$root/$dir");
    die "ERROR: no .pm file found under $root/$dir\n" if (scalar(@files) == $before);
}
@files = sort @files;

# Load modules the way gorgoned does (gorgone::class::core::load_module):
# gorgone::class::script installs a global $SIG{__DIE__} that prints and
# exit()s, and core.pm requires each module under `local $SIG{__DIE__} =
# 'IGNORE'` so optional requires guarded by eval (e.g. IO::Compress::Xz in
# Archive::Tar) don't kill the process. Preload it first, then mimic that.
# exit() is turned into die so a module calling it is reported, not fatal.
BEGIN { *CORE::GLOBAL::exit = sub { die "exit(" . ($_[0] // 0) . ") called while loading\n" }; }
local $SIG{__WARN__} = sub {};
{
    local $SIG{__DIE__} = 'IGNORE';
    eval { require 'gorgone/class/script.pm' } if (-f "$root/gorgone/class/script.pm");
}

my (@failed, @stale, @unknown_exclusions);
my $loaded = 0;
foreach my $rel (@files) {
    my $ok = eval { local $SIG{__DIE__} = 'IGNORE'; require $rel; 1 };
    my $err = $@;
    if ($excluded{$rel}) {
        push @stale, $rel if ($ok);
        next;
    }
    if ($ok) {
        $loaded++;
    } else {
        $err =~ s/\(\@INC[^)]*\)/(\@INC ...)/s;
        $err =~ s/\s+$//;
        push @failed, "$rel\n    $err";
    }
}
my %present = map { $_ => 1 } @files;
@unknown_exclusions = grep { !$present{$_} } sort keys %excluded;

print "perl-modules-check: " . scalar(@files) . " files, $loaded loaded, "
    . scalar(keys %excluded) . " excluded\n";
print "ERROR: excluded file not found (stale exclusion): $_\n" foreach (@unknown_exclusions);
print "ERROR: excluded file now loads, remove it from the exclusions (stale exclusion): $_\n" foreach (@stale);
print "ERROR: cannot load $_\n" foreach (@failed);

CORE::exit((@failed || @stale || @unknown_exclusions) ? 1 : 0);
