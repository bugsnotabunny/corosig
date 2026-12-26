#!/usr/bin/perl
# Builds the aggregated Concepts API page. doxybook2 1.5.0 has no handling
# for kind="concept" compounds, so concepts vanish from the generated
# markdown entirely; this tool recreates them straight from the doxygen XML:
# one section per namespace with the two-column table (declaration | brief)
# followed by detail blocks (anchor + raw ```cpp fence + brief). The page is
# emitted BEFORE the clang-format pass, so the fences get formatted and
# tools/synopsize.pl colors them like every other signature block.
#
# usage: concepts.pl <xml-dir> <out.md>
use strict;
use warnings;

my ($xmldir, $outfile) = @ARGV;
die "usage: $0 <xml-dir> <out.md>\n" unless $xmldir && $outfile;

sub xdec {
    my ($s) = @_;
    $s = "" unless defined $s;
    $s =~ s/&lt;/</g;
    $s =~ s/&gt;/>/g;
    $s =~ s/&quot;/"/g;
    $s =~ s/&#(\d+);/chr $1/ge;
    $s =~ s/&amp;/&/g;
    return $s;
}
sub slug {
    my ($n) = @_;
    $n =~ tr/A-Z/a-z/;
    $n =~ s/[_\s]/-/g;
    return $n;
}
sub esc {
    my ($s) = @_;
    $s =~ s/&/&amp;/g;
    $s =~ s/</&lt;/g;
    $s =~ s/>/&gt;/g;
    $s =~ s/(?<!\\)\|/\\|/g;
    return $s;
}

my @files = sort glob("$xmldir/concept*.xml");
my (%byns, %seenid);
for my $xf (@files) {
    open(my $h, '<', $xf) or die "open $xf: $!\n";
    local $/;
    my $x = <$h>;
    close $h;
    my ($cdef) =
      $x =~ m{<compounddef id="[^"]+" kind="concept">(.*?)</compounddef>}s;
    next unless defined $cdef;
    my ($fq) = $cdef =~ m{<compoundname>([^<]+)</compoundname>};
    next unless defined $fq && $fq =~ /^corosig::/;
    my ($brief) = $cdef =~ m{<briefdescription>(.*?)</briefdescription>}s;
    $brief //= "";
    # strip doxygen markup BEFORE decoding entities, or code angle brackets
    # (&lt;T&gt;) would be mistaken for tags and destroyed
    $brief =~ s/<[^>]+>//g;
    $brief = xdec($brief);
    $brief =~ s/\s+/ /g;
    $brief =~ s/^\s+|\s+$//g;
    my ($init) = $cdef =~ m{<initializer>(.*?)</initializer>}s;
    next unless defined $init;
    $init =~ s/<[^>]+>//g;
    $init = xdec($init);
    $init =~ s/[ \t]+\n/\n/g;
    $init =~ s/^\s+|\s+$//mg;

    my @parts = split /::/, $fq;
    my $name = pop @parts;
    my $ns = "Namespace " . join("::", @parts);
    my $id = 'concept-' . slug($name);
    my $n = ++$seenid{$id};
    $id .= "-$n" if $n > 1;

    # declaration cell: template line <br> concept [Name](#anchor) = constraint
    my @ilines = grep { /\S/ } split /\n/, $init;
    my ($tmpl, @rest) =
      @ilines && $ilines[0] =~ /^template\s*</
      ? ($ilines[0], @ilines[1 .. $#ilines])
      : ("", @ilines);
    my $decl = join(" ", @rest);
    $decl =~ s/\s+/ /g;
    $decl =~ s/\s*([()])\s*/$1/g;
    $decl =~ s/\s*,\s*/, /g;
    my $anchor = "\x02**[$name](\#$id)**\x03";
    my $scope = @parts ? join("::", @parts) . "::" : "";
    $decl =~ s/\Q$fq\E/$scope$anchor/
      or $decl =~ s/(?<![\w:])\Q$name\E/$anchor/;
    # a constraint mentioning requires(...) shows without its clause at all
    # (cutting mid-expression would leave a dangling &&); plain boolean
    # constraints like `A || B` stay as-is
    $decl =~ s/\s*=\s*[^=]*\brequires\b.*//;
    my $cell = length $tmpl ? "$tmpl\x01$decl" : $decl;
    $cell = esc($cell);
    $cell =~ s/\x01/<br>/g;
    $cell =~ s/\x02//g;
    $cell =~ s/\x03//g;

    my $detail =
      qq{<a id="$id"></a>\n\n```cpp\n$init\n```\n\n}
      . (length $brief ? "$brief \n" : "");
    push @{ $byns{$ns} }, {
        cell   => $cell,
        brief  => esc($brief),
        detail => $detail,
    };
}

my $body = "---\ntitle: Concepts\ntype: docs\n---\n";
my $count = 0;
for my $ns (sort { length($a) <=> length($b) or $a cmp $b } keys %byns) {
    my $tab = join("", map { "| $_->{cell} | $_->{brief} |\n" } @{ $byns{$ns} });
    $body .= "\n## $ns\n\n| Declaration    | Description    |\n";
    $body .= "| -------------- | -------------- |\n$tab";
    $body .= "\n## ${ns} Documentation\n";
    $body .= join("\n", map { $_->{detail} } @{ $byns{$ns} });
    $count += @{ $byns{$ns} };
}

open(my $out, '>', $outfile) or die "open $outfile: $!\n";
print $out $body;
close $out;
warn "concepts: $count concepts\n";
