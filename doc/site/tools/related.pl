#!/usr/bin/perl
# Adds a "Related functions" section to every class page listing the
# namespace-scope functions whose signature takes or returns that class, and
# appends the same declarations to the tail of the Class synopsis block.
#
# Also relocates CLASS TEMPLATE DEDUCTION GUIDES (doxygen models them as
# namespace functions with an empty <type>, so doxybook2 lists them among the
# free functions with a truncated signature): their namespace table rows and
# detail blocks are deleted, and they are re-emitted from the XML on their
# target class page — a "Deduction guides" section plus the same lines at the
# head of the Class synopsis tail, with the full `-> Type<...>` restored.
#
# Declarations are copied verbatim from the namespace detail fences (before
# clang-format runs, which then normalizes them) with a /*X@href*/ sentinel
# glued to the function name. The Related functions section itself carries
# each function's FULL documentation (anchor + signature fence + prose)
# copied from the namespace page under a local `related-<anchor>` id (user
# 2026-12-26), and the synopsis-tail sentinels link those local anchors.
# Must therefore run BEFORE the clang-format-docs and synopsize.pl passes.
#
# usage: related.pl <api-content-root> <xml-dir>
use strict;
use warnings;

my ($api_root, $xmldir) = @ARGV;
die "usage: $0 <api-root> <xml-dir>\n" unless $api_root && $xmldir;

sub slurp {
    my ($path) = @_;
    open(my $f, '<', $path) or die "open $path: $!\n";
    local $/;
    my $t = <$f>;
    close $f;
    return $t;
}

# Flatten markdown links / inline code left by doxybook2 in table briefs.
sub clean {
    my ($s) = @_;
    return "" unless defined $s;
    1 while $s =~ s/\[([^\]]*)\]\([^)]*\)/$1/g;
    $s =~ s/`//g;
    $s =~ s/\\([<>|&\\])/$1/g;
    $s =~ s/\s+/ /g;
    $s =~ s/^\s+|\s+$//g;
    return $s;
}

# --- harvest deduction guides from the doxygen XML --------------------------
# decode: doxygen entities -> text (amp last so &amp;gt; stays literal)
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
sub gslug { my ($n) = @_; $n =~ tr/A-Z/a-z/; $n =~ s/[_\s]/-/g; return $n; }

my @guides;    # in XML file order
if (opendir(my $xd, $xmldir)) {
    for my $xf (sort grep { /^namespace.*\.xml$/ } readdir $xd) {
        (my $base = $xf) =~ s/\.xml$//;
        my $x = slurp("$xmldir/$xf");
        while ($x =~ m{<memberdef kind="function"[^>]*>(.*?)</memberdef>}sg) {
            my $b = $1;
            next unless $b =~ m{<type></type>};
            my ($name) = $b =~ m{<name>([^<]+)</name>};
            my ($args) = $b =~ m{<argsstring>([^<]*)</argsstring>};
            next unless defined $name && defined $args && $args =~ /-&gt;/;
            my ($def) = $b =~ m{<definition>([^<]*)</definition>};
            my $tmpl = "";
            if ($b =~ m{<templateparamlist>(.*?)</templateparamlist>}s) {
                my @p = $1 =~ m{<type>([^<]*)</type>}g;
                $tmpl = "template <" . join(", ", map { xdec($_) } @p) . ">"
                  if @p;
            }
            my $anchor = "function-" . gslug($name);
            push @guides, {
                src    => $base,
                name   => $name,
                anchor => $anchor,
                def    => xdec($def),
                args   => xdec($args),
                tmpl   => $tmpl,
            };
        }
    }
    closedir $xd;
}

# --- class pages: unambiguous tail name -> file ----------------------------
my (%cls, %cs);
opendir(my $cd, "$api_root/Classes") or die "Classes dir: $!\n";
for my $f (sort readdir $cd) {
    next unless $f =~ /^(?:class|struct|union)(.+)\.md$/;
    my $tail = (split /_1_1/, $1)[-1];
    next unless defined $tail && $tail =~ /^[A-Za-z_]\w*$/;
    $cs{$tail}++;
    $cls{$tail} = $f;
}
closedir $cd;
my @tails = grep { $cs{$_} == 1 } keys %cls;

# resolve each guide to its target class page (unresolvable guides stay in
# the namespace listing rather than being dropped); build the declaration
# lines with the /*X@#anchor*/ sentinel and the full `-> Type<...>` restored
my %grel;
@guides = grep {
    if (!$cs{$_->{name}}) {
        warn "related: deduction guide $_->{name} has no unique class page,"
          . " left in namespace\n";
        0;
    }
    else { 1 }
} @guides;
my %gidseen;
for my $g (@guides) {
    my $id = 'deduction-guide-' . gslug($g->{name});
    my $n = ++$gidseen{$id};
    $id .= "-$n" if $n > 1;
    my $sent = '/*X@#' . $id . '*/';
    (my $decl = $g->{def}) =~ s/([A-Za-z_~]\w*)\s*$/$sent$1/;
    $decl .= $g->{args} . ';';
    my @lines = grep { length } $g->{tmpl}, $decl;
    push @{ $grel{ $g->{name} } }, { id => $id, lines => \@lines };
}

# --- collect namespace-scope functions (table row + detail fence body) ----
my @nsfiles;
if (opendir(my $d, "$api_root/Namespaces")) {
    @nsfiles = sort {
        (() = $a =~ /_1_1/g) <=> (() = $b =~ /_1_1/g) or $a cmp $b
    } grep { /^namespace.*\.md$/ } readdir $d;
    closedir $d;
}

my @funcs;
for my $nf (@nsfiles) {
    my $path = "$api_root/Namespaces/$nf";
    my $text = slurp($path);
    (my $nbase = $nf) =~ s/\.md$//;

    # strip deduction guide rows + detail blocks: they belong to class pages
    my $cut = 0;
    for my $g (@guides) {
        next unless $g->{src} eq $nbase;
        $cut += ($text =~ s{^\|.*\*\*\[\Q$g->{name}\E\]\([^)]*\#$g->{anchor}\)\*\*.*\|\n}{}mg);
        while ($text =~ s{<a id="\Q$g->{anchor}\E"><\/a>\n\n```cpp\n.*?\n```\n\n}{}s) {
            $cut++;
        }
    }
    if ($cut) {
        open(my $w, '>', $path) or die "open $path: $!\n";
        print $w $text;
        close $w;
        warn "related: stripped $cut deduction guide fragment(s) from $nf\n";
    }

    my %blocks;
    while ($text =~ /<a id="([^"]+)"><\/a>\n\n```cpp\n(.*?)\n```/sg) {
        push @{ $blocks{$1} }, $2;
    }
    # full detail blocks (anchor + fence + docs prose), same per-anchor order
    my %detail;
    for my $blk (split /(?m)^(?=<a id=")/, $text) {
        my ($id) = $blk =~ /^<a id="([^"]+)"><\/a>/;
        next unless defined $id;
        my ($raw) = $blk =~ /^(.*?)(?=^## |\z)/ms;
        push @{ $detail{$id} }, $raw if defined $raw;
    }
    my ($table) = $text =~ /^## Functions\n(.*?)(?=^## |\z)/ms;
    next unless $table;
    for my $row (split /^/, $table) {
        my ($name, $page, $anchor) =
            $row =~ m{\*\*\[([^\]]+)\]\(([^)#]+)\#([^)]+)\)\*\*};
        next unless defined $name;
        my ($brief) = $row =~ m{.*<br>((?:\\.|[^|\\])*)\s*\|\s*$};
        my $body = $blocks{$anchor};
        next unless $body && @$body;
        push @funcs, {
            name   => $name,
            page   => $page,
            anchor => $anchor,
            href   => "$page#$anchor",
            brief  => clean($brief),
            body   => shift @$body,
            detail => do { my $d = $detail{$anchor}; $d && @$d ? shift @$d : undef },
        };
    }
}

# --- match: signature mentions the class as a type -------------------------
my %rel;
for my $fn (@funcs) {
    my $probe = $fn->{body};
    $probe =~ s/\s+requires.*//s;      # constraints are not take/return
    $probe =~ s/\s*::\s*/::/g;         # normalize qualified names
    $probe =~ s/\Q$fn->{name}\E\s*\(/(/s;    # the function's own name
    for my $t (@tails) {
        push @{ $rel{$t} }, $fn if $probe =~ /(?<!::)\b\Q$t\E\b/;
    }
}

# one synopsis entry: brief comment, then the raw fence body with the
# sentinel glued to the function name and a terminating semicolon; the
# sentinel targets the LOCAL related-<anchor> id (synopsize decodes %2A/*)
sub entry_lines {
    my ($fn, $rid) = @_;
    my @bl = grep { /\S/ } split /\n/, $fn->{body};
    (my $target = '#' . $rid) =~ s/\*/%2A/g;
    $target =~ s{/}{%2F}g;
    my $sent = '/*X@' . $target . '*/';
    my $name = $fn->{name};
    my $done = 0;
    for my $l (@bl) {
        if (!$done && $l =~ s/(?<![\w~])\Q$name\E(?=\s*\()/$sent$name/) {
            $done = 1;
        }
    }
    if (!$done && @bl) {    # spacing between name and ( should not happen
        $bl[0] =~ s/(?<![\w~])\Q$name\E/$sent$name/ and $done = 1
          or warn "related: name '$name' not found in its fence body\n";
    }
    $bl[-1] =~ s/\s+$//;
    $bl[-1] .= ';' unless $bl[-1] =~ /;\s*$/;
    my @out;
    push @out, "// $fn->{brief}" if length $fn->{brief};
    push @out, @bl;
    return @out;
}

my ($decls, $gdecls, $pages) = (0, 0, 0);
for my $t (sort keys %{ { %rel, %grel } }) {
    my $file = "$api_root/Classes/$cls{$t}";
    my $text = slurp($file);

    my (@tail, $sects);
    if (my $gs = $grel{$t}) {
        push @tail, @{ $_->{lines} } for @$gs;
        $gdecls += @$gs;
        $sects = "## Deduction guides\n\n" . join("\n\n",
            map { qq{<a id="$_->{id}"></a>\n\n```cpp\n}
                  . join("\n", @{ $_->{lines} }) . "\n```" } @$gs) . "\n\n";
    }
    if (my $rs = $rel{$t}) {
        my %used;
        my $docs = "";
        for my $fn (@$rs) {
            my $base = 'related-' . $fn->{anchor};
            my $n = ++$used{$base};
            my $rid = $n > 1 ? "$base-$n" : $base;
            push @tail, entry_lines($fn, $rid);
            if (defined $fn->{detail}) {
                my $blk = $fn->{detail};
                # only the leading anchor: same-id anchors exist elsewhere
                $blk =~ s/<a id="\Q$fn->{anchor}\E"><\/a>/<a id="$rid"><\/a>/;
                $blk =~ s/\s+$//;
                $docs .= "\n" . $blk . "\n";
            }
            else {
                warn "related: $fn->{name} detail block not found\n";
            }
        }
        $decls += @$rs;
        $sects .= "## Related functions\n$docs\n";
    }
    my $tailtext = join("\n", @tail);

    if ($text =~ s{(## Class synopsis\n\n```cpp\n)(.*?)(\n```\n)}{
        $1 . $2 . "\n" . $tailtext . $3 . "\n" . $sects
    }se) {
        $pages++;
    }
    else {
        $text =~ s/\s*$//;
        $text .= "\n\n$sects";
        $pages++;
        warn "related: $cls{$t} has no Class synopsis, sections appended at EOF\n";
    }
    open(my $out, '>', $file) or die "open $file: $!\n";
    print $out $text;
    close $out;
}
warn "related: $gdecls deduction guides + $decls related declarations"
  . " linked into $pages class pages\n";
