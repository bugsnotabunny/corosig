#!/usr/bin/perl
# Rewrites doxybook2's Classes/_index.md: the folder index is a nested bullet
# tree (namespaces -> classes -> nested types, brief glued after <br>). Turn
# it into the standard per-namespace `| Declaration | Description |` tables
# used by the Files/Namespaces/aggregation pages. Left cell = kind plus the
# class path relative to its namespace (nested types keep their parent, e.g.
# Channel::PullAwaiter); front matter (title/weight) is kept verbatim.
#
# usage: classes-index.pl <classes-index.md>
use strict;
use warnings;

my ($file) = @ARGV;
die "usage: $0 <classes-index.md>\n" unless $file;

open(my $fh, '<', $file) or die "open $file: $!\n";
local $/;
my $text = <$fh>;
close $fh;

my ($fm, $rest) = $text =~ /\A(---\n.*?\n---\n)(.*)\z/s
  or die "classes-index: no front matter in $file\n";

# idempotent: the content stage can rerun without a fresh doxybook2 pass
if ($rest =~ /^\|\s*Declaration\s*\|/m) {
    warn "classes-index: already converted, skipping\n";
    exit 0;
}

# markdown links -> plain text (same cleanup as the brief cells elsewhere);
# then neutralize cell-breaking pipes
sub clean_brief {
    my ($s) = @_;
    $s = "" unless defined $s;
    $s =~ s/^\s*<br>\s*//;
    1 while $s =~ s/\[([^\]]*)\]\([^)]*\)/$1/g;
    $s =~ s/\s+/ /g;
    $s =~ s/^\s+|\s+$//g;
    $s =~ s/(?<!\\)\|/\\|/g;
    return $s;
}

my (@order, %rows);
my (@ns, @cls);          # stacks of [indent, name]
for my $line (split /\n/, $rest) {
    my ($ind, $kind, $name, $url, $tail) =
      $line =~ /^((?: {4})*)\*\s+\*\*(\w+)\s+\[([^\]]+)\]\(([^)\s]+)\)\*\*(.*)$/
      or next;
    my $depth = length($ind) / 4;

    if ($kind eq "namespace") {
        @ns  = grep { $_->[0] < $depth } @ns;
        @cls = grep { $_->[0] < $depth } @cls;
        push @ns, [ $depth, $name ];
        next;
    }
    next unless $kind =~ /^(?:class|struct|union|enum)$/;

    @cls = grep { $_->[0] < $depth } @cls;
    my $sec = join("::", map { $_->[1] } @ns) || $name;
    my $path = join("::", (map { $_->[1] } @cls), $name);
    push @cls, [ $depth, $name ];

    push @order, $sec unless $rows{$sec};
    $rows{$sec} .= sprintf "| %s **[%s](%s)** | %s |\n",
      $kind, $path, $url, clean_brief($tail);
}

die "classes-index: no class entries found in $file\n" unless @order;

my $body = $fm;
for my $sec (@order) {
    $body .= "\n## $sec\n\n| Declaration    | Description    |\n";
    $body .= "| -------------- | -------------- |\n$rows{$sec}";
}
open(my $out, '>', $file) or die "open $file: $!\n";
print $out $body;
close $out;
warn "classes-index: tables for " . scalar(@order) . " namespaces\n";
