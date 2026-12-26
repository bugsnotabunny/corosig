#!/usr/bin/perl
# Doxygen 1.17 exposes trailing constraint expressions in a dedicated
# <requiresclause> element that doxybook2 1.5.0 does not parse. Fold each
# clause into the <argsstring> of its own scope (memberdef or compounddef) so
# downstream templates see it; templates extract it by splitting on
# " requires". Compounddef scope gets an <argsstring> inserted after
# </templateparamlist> when doxygen omitted one.
#
# usage: inject-requires.pl <xml-dir>
use strict;
use warnings;

my ($dir) = @ARGV;
die "usage: $0 <xml-dir>\n" unless $dir;

my $total = 0;
for my $f (glob("$dir/*.xml")) {
    open(my $fh, '<', $f) or die "open $f: $!\n";
    local $/;
    my $x = <$fh>;
    close $fh;
    my $n = 0;

    # member scope
    $x =~ s{(<memberdef\b[\s\S]*?</memberdef>)}{
        my $blk = $1;
        if ($blk =~ s{[ \t]*<requiresclause>\s*(.*?)\s*</requiresclause>\s*}{}s) {
            my $clause = $1;
            $clause =~ s/\s+/ /g;
            if ($clause ne "") {
                if ($blk =~ s{(<argsstring>)(.*?)(</argsstring>)}{$1$2 requires $clause$3}s) {
                    $n++;
                }
            }
        }
        $blk
    }ge;

    # compound scope
    if ($x =~ s{[ \t]*<requiresclause>\s*(.*?)\s*</requiresclause>\s*}{}s) {
        my $clause = $1;
        $clause =~ s/\s+/ /g;
        if ($clause ne "") {
            if ($x =~ s{(<compounddef\b[^>]*>[\s\S]*?)(<argsstring>[\s\S]*?</argsstring>)}
                      {$1 . tag_append($2, $clause)}e) {
                $n++;
            }
            elsif ($x =~ s{(</templateparamlist>\n)}
                      {"$1        <argsstring> requires $clause</argsstring>\n"}e) {
                $n++;
            }
            elsif ($x =~ s{(<compounddef\b[^>]*>\n)}
                      {"$1        <argsstring> requires $clause</argsstring>\n"}e) {
                $n++;
            }
        }
    }

    if ($n) {
        open(my $out, '>', $f) or die "open $f: $!\n";
        print $out $x;
        close $out;
        $total += $n;
    }
}
warn "inject-requires: folded $total requires clauses into argsstring\n";

sub tag_append {
    my ($tag, $clause) = @_;
    $tag =~ s{</argsstring>}{" requires $clause</argsstring>"}e;
    return $tag;
}
