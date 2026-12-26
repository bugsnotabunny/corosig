#!/usr/bin/perl
# Links class cross-references in the markdown documentation prose of
# generated API pages (front matter, code fences and raw-HTML lines skipped).
# Synopsis blocks are colored/linked by tools/synopsize.pl after formatting.
#
# usage: highlight-refs.pl <api-content-root> <classes-dir> <url-prefix>
use strict;
use warnings;

my ($api_root, $classes_dir, $url_prefix) = @ARGV;
die "usage: $0 <api-root> <classes-dir> <url-prefix>\n"
  unless $api_root && $classes_dir && $url_prefix;

# --- 1. short name -> permalink -------------------------------------------
my (%href, %seen);
opendir(my $cd, $classes_dir) or die "opendir $classes_dir: $!\n";
for my $f (sort readdir $cd) {
    next unless $f =~ /^(?:class|struct|union)(.+)\.md$/;
    my $mangled = $1;
    # file name = kind + '_' -mangled qualified name; corosig types only
    my @parts = split /_1_1/, $mangled;
    my $tail = $parts[-1];
    next unless defined $tail && length $tail;
    $seen{$tail}++;
    (my $slug = lc($f)) =~ s/\.md$//;
    $href{$tail} = $url_prefix . $slug . "/";
}
closedir $cd;
# drop ambiguous tails (two pages, same last name) to avoid wrong links
my @names = sort { length($b) <=> length($a) || $a cmp $b }
    grep { $seen{$_} == 1 } keys %href;
warn "highlight-refs: " . scalar(@names) . " linkable type names\n";

# --- 2. walk every generated page ------------------------------------------
my @files;
my @stack = ($api_root);
while (@stack) {
    my $d = pop @stack;
    opendir(my $dh, $d) or next;
    for my $e (readdir $dh) {
        next if $e eq '.' or $e eq '..';
        push @files, "$d/$e" if -f "$d/$e" && $e =~ /\.md$/;
        push @stack, "$d/$e" if -d "$d/$e";
    }
    closedir $dh;
}

for my $file (@files) {
    open(my $fh, '<', $file) or die "open $file: $!\n";
    local $/;
    my $text = <$fh>;
    close $fh;

    # own type name: never self-link the headline declaration
    my ($own) = ($file =~ /(?:class|struct|union)(.+)\.md$/);
    $own = defined $own ? (split /_1_1/, $own)[-1] : '';

    # class mentions in the markdown documentation prose
    $text = highlight_prose($text, $own);

    open(my $out, '>', $file) or die "open $file: $!\n";
    print $out $text;
    close $out;
}

# Wrap references to other types in documentation prose as markdown links,
# skipping front matter, code fences, raw-HTML lines and the synopsis block.
sub highlight_prose {
    my ($text, $own) = @_;
    my @lines = split /^/, $text;
    my ($fence, $in_syn, $fm, $no) = (0, 0, 0, 0);
    my $out = '';
    for my $line (@lines) {
        $no++;
        if ($no == 1 && $line =~ /^---\s*$/) { $fm = 1; $out .= $line; next; }
        if ($fm) { $fm = 0 if $line =~ /^---\s*$/; $out .= $line; next; }
        if ($line =~ /^\s*```/) { $fence = !$fence; $out .= $line; next; }
        if ($in_syn) {
            $in_syn = 0 if index($line, '</code></pre>') >= 0;
            $out .= $line;
            next;
        }
        if (index($line, '<pre class="corosig-synopsis"') >= 0) {
            $in_syn = 1;
            $out .= $line;
            next;
        }
        if ($fence or $line =~ /^\s*</) { $out .= $line; next; }
        $out .= linkify_line($line, $own);
    }
    return $out;
}

sub linkify_line {
    my ($line, $own) = @_;
    my ($nl) = $line =~ /(\r?\n?)$/;
    $line =~ s/\r?\n?$//;
    my $result = '';
    while ($line =~ /\G(\[[^\]]*\]\([^)]*\)|`[^`]*`|[^`\[]+|.)/gc) {
        my $tok = $1;
        if ($tok =~ /^\[/ && $tok =~ /\]\(/) {           # existing link
            $result .= $tok;
        }
        elsif ($tok =~ /^`(.*)`$/s) {                   # inline code span
            my $inner = $1;
            if (exists $href{$inner} and $inner ne $own) {
                $result .= "[`$inner`]($href{$inner})";
            } else {
                $result .= $tok;
            }
        }
        elsif (length($tok) == 1 && $tok !~ /[A-Za-z0-9_`]/) {
            $result .= $tok;    # stray [ or ` : pass through
        }
        else {
            my $ch = $tok;
            for my $n (@names) {
                next if $n eq $own;
                my $h = $href{$n};
                $ch =~ s{(?<![A-Za-z0-9_])\Q$n\E(?![A-Za-z0-9_])}
                       {[$n]($h)}g;
            }
            $result .= $ch;
        }
    }
    return $result . $nl;
}
