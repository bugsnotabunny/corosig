#!/usr/bin/perl
# Restyles doxybook2's summary tables into two columns: the WHOLE declaration
# in the left one, the brief description in the right one:
#   | Declaration | Description |
# (upstream splits them as: return type | name + params + <br> brief.)
#
# Only the directories passed as arguments are rewritten — the docs driver
# (xmake/modules/corosig_docs.lua) applies it to Files/ early, and to
# Namespaces/ only AFTER related.pl and free-index.pl have parsed those
# tables in the upstream row shape.
#
# Rows may contain raw pipes inside the name cell (operator|, `||` briefs);
# the cell boundary is located as the first "|" followed by "**[" and stray
# pipes get escaped on output. Tables whose rows lack that shape are skipped.
#
# usage: file-tables.pl <dir> [<dir>...]
use strict;
use warnings;

die "usage: $0 <dir> [...]\n" unless @ARGV;

my $HDR = qr/^\|\s*\|\s*Name\s*\|\s*$/;
my $SEP = qr/^\|\s*-{6,}\s*\|\s*-{6,}\s*\|\s*$/;

# logical two-cell split; returns undef for rows of unexpected shape
sub row_split {
    my ($line) = @_;
    return unless $line =~ /^\|(.*)\|\s*$/;
    return unless $1 =~ /^(.*?)\|\s*(\*\*\[.*)$/s;
    my ($c1, $c2) = ($1, $2);
    $c1 =~ s/^\s+|\s+$//g;
    $c2 =~ s/\s+$//g;
    return [ $c1, $c2 ];
}
sub esc {
    my ($s) = @_;
    # link destinations must survive intact: pipes inside them become %7C
    # (goldmark table-splits on raw | yet keeps \| literally in URLs)
    my @urls;
    $s =~ s{\]\(([^)]*)\)}{push @urls, $1; "\x04"}ge;
    $s =~ s/(?<!\\)\|/\\|/g;
    my $i = 0;
    $s =~ s{\x04}{
        my $u = $urls[$i++];
        $u =~ s/\|/%7C/g;
        "]($u)";
    }ge;
    return $s;
}

my ($tables, $rows) = (0, 0);
for my $dir (@ARGV) {
    opendir(my $fd, $dir) or die "opendir $dir: $!\n";
    for my $f (sort readdir $fd) {
        next unless $f =~ /\.md$/ && $f ne "_index.md";
        my $path = "$dir/$f";
        open(my $h, '<', $path) or die "open $path: $!\n";
        my @lines = <$h>;
        close $h;

        my $changed = 0;
        for (my $i = 0; $i < @lines; $i++) {
            next unless $lines[$i] =~ $HDR;
            next unless defined $lines[$i + 1] && $lines[$i + 1] =~ $SEP;

            my $start = $i + 2;
            my $j = $start;
            my (@body, $ok);
            $ok = 1;
            while ($j < @lines && $lines[$j] =~ /^\|/) {
                my $c = row_split($lines[$j]);
                $ok = 0, last if !$c;
                push @body, $c;
                $j++;
            }
            next if !$ok || !@body;

            $lines[$i] = "| Declaration    | Description    |\n";
            for my $k (0 .. $#body) {
                my ($tcell, $ncell) = @{ $body[$k] };
                my $brief = "";
                # the first <br> in the name cell ends the declaration; a
                # <br> inside the type cell (template line over the return
                # type) stays as a break within the merged declaration
                if ($ncell =~ /^(.*?)<br>(.*)$/s) { ($ncell, $brief) = ($1, $2); }
                for ($tcell, $ncell, $brief) {
                    s/\s+/ /g;
                    s/^\s+|\s+$//g;
                }
                my $decl = join(" ", grep { length } $tcell, $ncell);
                $lines[$start + $k] =
                  "| " . esc($decl) . " | " . esc($brief) . " |\n";
            }
            $rows += @body;
            $tables++;
            $changed = 1;
            $i = $j - 1;
        }

        next unless $changed;
        open(my $out, '>', $path) or die "open $path: $!\n";
        print $out @lines;
        close $out;
    }
    closedir $fd;
}
warn "file-tables: restyled $tables tables ($rows rows)\n";
