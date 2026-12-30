#!/usr/bin/perl
# Usage: perl-modules-check.pl <exclude-file> <lib-root> <dir>...
# Requires every .pm under <dir>; fails on a load error or a stale exclusion.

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

# Load like gorgone::class::core::load_module (local $SIG{__DIE__}='IGNORE'); exit() becomes die.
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
