#!/usr/bin/perl
# Builds the aggregated Functions / Variables / Aliases API pages from the
# RAW (pre-synopsize) namespace pages. Each namespace section is a
# two-column table (whole declaration | brief), followed by the detail
# blocks (anchor + ```cpp fence + prose) copied verbatim from the namespace
# page; tools/synopsize.pl must therefore run AFTER this tool to color the
# copied fences, and clang-format-docs BEFORE it to normalize them.
#
# usage: free-index.pl <namespaces-dir> <heading> <id-prefix[,prefix..]> <out.md>
#   heading:   Functions | Variables | Aliases
#   id-prefix: function  | variable  | using,typedef
use strict;
use warnings;

my ($nsdir, $heading, $idpfx, $outfile) = @ARGV;
die "usage: $0 <ns-dir> <heading> <id-prefix[,prefix..]> <out.md>\n"
  unless $nsdir && $heading && $idpfx && $outfile;

my %section = (Variables => "Attributes", Aliases => "Types");
my $table_section = $section{$heading} // $heading;
my @prefixes = split /,/, $idpfx;

my @pages;
push @pages, "$nsdir/namespacecorosig.md" if -e "$nsdir/namespacecorosig.md";
push @pages, sort glob("$nsdir/namespacecorosig_1_1*.md");

my $body = "---\ntitle: $heading\ntype: docs\n---\n";
my $count = 0;

# flatten a signature fence body to one markdown line; the leading
# template<...> header (possibly wrapped) goes onto its own <br> line
sub decl_cell {
    my ($body, $name, $id) = @_;
    my @lines = grep { /\S/ } split /\n/, $body;
    my ($i, $tmpl) = (0, "");
    if (@lines && $lines[0] =~ /^template\s*</) {
        my @tl;
        while ($i < @lines) {
            push @tl, $lines[$i++];
            last if $tl[-1] =~ />/;
        }
        $tmpl = join(" ", @tl);
        $tmpl =~ s/\s+/ /g;
    }
    my $decl = join(" ", @lines[$i .. $#lines]);
    $decl =~ s/\s+/ /g;
    $decl =~ s/\s*\(\s*/(/g;
    $decl =~ s/\s*\)/)/g;
    $decl =~ s/\)(requires|const|noexcept)\b/) $1/g;    # keep trailing words spaced
    $decl =~ s/\s*,\s*/, /g;
    $decl =~ s/;\s*$//;
    my $cell = length $tmpl ? "$tmpl\x01$decl" : $decl;

    # park a marker where the declared name sits (functions open a paren
    # after it, variables / aliases just stand alone), escape the text, then
    # splice the bold link in so its URL never sees entity mangling
    my $n = quotemeta $name;
    my $hit = ($cell =~ s/(?<![\w~])$n(?=\s*\()/\x02/)
      || ($cell =~ s/(?<![\w~])$n(?![\w(])/\x02/);
    warn "free-index: '$name' not found in its signature\n" unless $hit;
    $cell =~ s/&(?!(amp|lt|gt|quot|#)\w*;)/&amp;/g;
    $cell =~ s/</&lt;/g;
    $cell =~ s/>/&gt;/g;
    $cell =~ s/(?<!\\)\|/\\|/g;
    $cell =~ s/\x01/<br>/g;
    (my $text = $name) =~ s/(?<!\\)\|/\\|/g;
    (my $frag = $id) =~ s/\|/%7C/g;   # goldmark keeps \| in link destinations
    $cell =~ s/\x02/**[$text](\#$frag)**/g;
    return $cell;
}

for my $p (@pages) {
    open(my $fh, '<', $p) or die "open $p: $!\n";
    local $/;
    my $t = <$fh>;
    close $fh;
    my ($ns) = $t =~ /^title:\s*(.+)$/m;
    next unless defined $ns;

    # summary table rows (upstream doxybook2 shape):
    # | type | **[NAME](page#id)** ...<br>brief |
    my ($table) =
      $t =~ /^## \Q$table_section\E\n\n(.*?)\n\n(?=## |\z)/ms;
    next unless defined $table;
    my @entries;
    for my $row (split /\n/, $table) {
        my ($name, $id);
        for my $pf (@prefixes) {
            ($name, $id) =
              $row =~ m{\|\s*\*\*\[(.+?)\]\([^)#]*#(\Q$pf\E-[^)]+)\)\*\*};
            last if defined $name;
        }
        next unless defined $name;
        my ($rest) = $row =~ m{\Q$id\E\)\*\*(.*)\|\s*$};
        my ($brief) = $rest =~ m{<br>(.+)$}s;
        if (defined $brief) {
            $brief =~ s/\[([^\]]*)\]\([^)]*\)/$1/g;
            $brief =~ s/`//g;
            $brief =~ s/\\([<>|])/$1/g;
            $brief =~ s/\s+/ /g;
            $brief =~ s/^\s+|\s+$//g;
            $brief =~ s/(?<!\\)\|/\\|/g;
        }
        push @entries, { name => $name, id => $id, brief => $brief // "" };
    }
    next unless @entries;

    # operators sink below the ordinary symbols (stable within both groups);
    # the detail sections follow the same order
    @entries = (
        (grep { $_->{name} !~ /^operator(?:[\s\W]|$)/ } @entries),
        (grep { $_->{name} =~  /^operator(?:[\s\W]|$)/ } @entries),
    );

    # raw detail blocks keyed by anchor id (anchor + fence + prose)
    my %detail;
    for my $blk (split /(?m)^(?=<a id=")/, $t) {
        my ($id) = $blk =~ m{^<a id="([^"]+)">};
        next unless defined $id;
        ($detail{$id}) = $blk =~ /^(.*?)(?=^## |\z)/ms;
    }

    my ($tab, $docs) = ("", "");
    for my $e (@entries) {
        my $blk = delete $detail{ $e->{id} };
        next unless defined $blk;
        my ($fence) = $blk =~ /^```cpp\n(.*?)\n```/ms;
        next unless defined $fence;
        my $cell;
        if ($heading eq "Functions") {
            # names only: signatures, template headers and constraints clutter
            # the table; the full declaration lives in the detail section
            (my $text = $e->{name}) =~ s/(?<!\\)\|/\\|/g;
            (my $frag = $e->{id}) =~ s/\|/%7C/g;
            $cell = "**[$text](\#$frag)**";
        }
        else {
            $cell = decl_cell($fence, $e->{name}, $e->{id});
        }
        $tab .= "| $cell | $e->{brief} |\n";
        $blk =~ s/\s+$//;
        $docs .= "\n" . $blk . "\n";
        $count++;
    }
    next unless $tab ne "";

    $body .= "\n## $ns\n\n| Declaration    | Description    |\n";
    $body .= "| -------------- | -------------- |\n$tab";
    $body .= "\n## ${ns} Documentation\n$docs";
}

open(my $out, '>', $outfile) or die "open $outfile: $!\n";
print $out $body;
close $out;
warn "free-index: $heading: $count symbols\n";
