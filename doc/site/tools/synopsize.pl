#!/usr/bin/perl
# Converts the plain clang-formatted ```cpp synopsis fences emitted by
# templates/class_members_tables.tmpl into the colored, linked monokai HTML
# block (matching Hugo/chroma output). Run AFTER the clang-format-docs pass.
#
# Member names carry an inline /*X*/ sentinel; this tool resolves each label:
#   1. nested class with its own page      -> that page's permalink
#   2. anchor present on this page         -> same-page #anchor
#   3. anchor present on a base-class page -> base permalink + #anchor
#   4. otherwise                            -> plain text
# Type-name cross-references get <a class=tr> (same rules as highlight-refs).
# A sentinel may carry an explicit target, /*X@href*/ (emitted by
# tools/related.pl), which bypasses anchor resolution; %2A/%2F inside it are
# '*'/'/' (comment-safe escapes).
# The "## Related functions" fences get the same treatment as the synopsis.
#
# usage: synopsize.pl <api-content-root> <url-prefix> [<xml-dir>]
use strict;
use warnings;

my ($api_root, $url_prefix, $xmldir) = @ARGV;
die "usage: $0 <api-root> <url-prefix> [<xml-dir>]\n"
  unless $api_root && $url_prefix;

my %KW = map { $_ => 1 } qw(
  template typename class struct union enum static constexpr consteval
  const explicit virtual using inline noexcept operator new delete mutable friend
  requires concept
);
my @KINDS = qw(function variable typedef enum define friend slot signal);
my $LABEL_RE = qr{operator\s*(?:new\[\]|delete\[\]|new|delete)|operator\s*(?:\(\)|\[\]|[<>=!+\-*\/%^~&|,]+)|operator\s+(?:bool|[A-Za-z_]\w*)|[A-Za-z_~]\w*};

# class pages: tail -> permalink (ambiguous tails dropped)
my (%page, %seen);
opendir(my $cd, "$api_root/Classes") or die "Classes dir: $!\n";
for my $f (sort readdir $cd) {
    next unless $f =~ /^(?:class|struct|union)(.+)\.md$/;
    my $tail = (split /_1_1/, $1)[-1];
    next unless defined $tail && length $tail;
    $seen{$tail}++;
    $page{$tail} = $f;
}
closedir $cd;
my %types = map { $_ => $url_prefix . lc($page{$_}) . "" } grep { $seen{$_} == 1 } keys %page;
for (values %types) { s/\.md$/\// }

my $KW_S = '<span style=color:#66d9ef>%s</span>';
my $OP_S = '<span style=color:#f92672>%s</span>';
my $NM_S = '<span style=color:#ae81ff>%s</span>';
my $CM_S = '<span style=color:#75715e>%s</span>';
my $WRAP = qq{<div class="hextra-code-block hx:relative hx:mt-6 hx:first:mt-0 hx:group/code"><div><div class="highlight"><pre class="corosig-synopsis" tabindex="0" style="color:#f8f8f2;background-color:#272822;-moz-tab-size:4;-o-tab-size:4;tab-size:4;-webkit-text-size-adjust:none"><code class="language-cpp" data-lang="cpp">};
my $ENDW = '</code></pre></div></div></div>';

# anchor id sets per page file name, lazily loaded
my %ids;
sub page_ids {
    my ($file) = @_;
    return $ids{$file} if exists $ids{$file};
    my %set;
    if (open(my $f, '<', $file)) {
        local $/;
        my $t = <$f>;
        close $f;
        $set{$1} = 1 while $t =~ /<a id="?([^">\s]+)"?>/g;
    }
    return $ids{$file} = \%set;
}

sub slug {
    my ($name) = @_;
    $name =~ tr/A-Z/a-z/;
    $name =~ s/[_\s]/-/g;
    return $name;
}

# find a member's href given its label and the page context
sub resolve {
    my ($label, $own_ids, $own_file, $bases) = @_;
    my $s = slug($label);
    for my $k (@KINDS) {
        return "#$k-$s" if exists $own_ids->{"$k-$s"};
    }
    # base pages
    for my $b (@$bases) {
        my ($bfile, $bhref) = @$b;
        my $ids = page_ids($bfile);
        for my $k (@KINDS) {
            return "$bhref#$k-$s" if exists $ids->{"$k-$s"};
        }
    }
    return undef;
}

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

my $converted = 0;
my $sigs = 0;
for my $file (@files) {
    open(my $fh, '<', $file) or die "open $file: $!\n";
    local $/;
    my $text = <$fh>;
    close $fh;

    my ($own) = ($file =~ /(?:class|struct|union)(.+)\.md$/);
    $own = defined $own ? (split /_1_1/, $own)[-1] : '';
    my $own_ids = page_ids($file);
    my $touched = 0;

    my @bases = find_bases($text);
    my $classreq = class_requires($file);

    if ($text =~ /## Class synopsis/) {
        $text =~ s{(## Class synopsis\n\n```cpp\n)(.*?)(\n```)}{
            convert_block($2, $own, $own_ids, \@bases, $classreq,
                "## Class synopsis")
        }ges;
        $converted++;
        $touched = 1;
    }

    # related-functions block emitted by tools/related.pl after the synopsis
    if ($text =~ /## Related functions/) {
        $text =~ s{(## Related functions\n\n```cpp\n)(.*?)(\n```)}{
            convert_block($2, $own, $own_ids, \@bases, "",
                "## Related functions")
        }ges;
        $converted++;
        $touched = 1;
    }

    # member signature fences (all API pages, incl. namespaces/files): the
    # details templates put each fence right after its <a id=...></a> anchor
    my $n = ($text =~ s{(<a id="[^"]+"><\/a>\n\n)```cpp\n(.*?)\n```}{
        $1 . sig_html($2, $own, $own_ids, \@bases)
    }ges);
    if ($n) { $sigs += $n; $touched = 1; }

    next unless $touched;
    open(my $out, '>', $file) or die "open $file: $!\n";
    print $out $text;
    close $out;
}
warn "synopsize: converted $converted synopsis blocks, $sigs signature fences\n";

# class-level constraint clause from the doxygen XML (compound-scope argsstring
# created by tools/inject-requires.pl); already entity-encoded, HTML-safe
sub class_requires {
    my ($file) = @_;
    return "" unless $xmldir;
    my ($base) = $file =~ m{([^/]+)\.md$};
    my $xml = "$xmldir/$base.xml";
    return "" unless defined $base && -e $xml;
    open(my $f, '<', $xml) or return "";
    local $/;
    my $x = <$f>;
    close $f;
    my ($clause) = $x =~ m{<argsstring>\s+requires\s(.*?)</argsstring>}s;
    return "" unless defined $clause;
    $clause =~ s/\s+/ /g;
    $clause =~ s/^\s+|\s+$//g;
    return $clause eq "" ? ""
      : "<span style=color:#66d9ef>requires</span> $clause ";
}

# base classes named in the synopsis header line: "struct corosig::X : A, B {"
sub find_bases {
    my ($text) = @_;
    my @bases;
    return @bases
      unless $text =~ /^```cpp\n(?:.*\n)*?^\s*[\w:]+\s+[\w:]+\s*:\s*([^\{\n]+)\s*\{/m;
    for my $b (split /,/, $1) {
        $b =~ s{/\*XREQ\*/}{}g;
        $b =~ s/^\s+|\s+$//g;
        next unless $b =~ /::/;
        my $mangled = join("_1_1", split /::/, $b);
        for my $cf (grep { -e $_ }
            map { "$api_root/Classes/$_$mangled.md" } qw(class struct union)) {
            (my $ch = $cf) =~ s{.*/}{};
            $ch =~ s/\.md$//;
            push @bases, [$cf, "$url_prefix" . lc($ch) . "/"];
        }
    }
    return @bases;
}

# clang-formatted signature fence -> colored/linked HTML block (no member
# separators; the anchor line above it already positions fragment links)
sub sig_html {
    my ($code, $own, $own_ids, $bases) = @_;
    my @lines = grep { /\S/ } split /\n/, $code;
    my $body = join("\n",
        map { tokenize_line($_, $own, $own_ids, $bases) } @lines);
    return "$WRAP$body$ENDW";
}

# invisible chars tokenize_line deletes from a line: the /*X*/ and /*X@..*/
# sentinels plus the whitespace they swallow. clang-format aligned the
# continuation lines against these comments' width; after conversion the
# declaration renders that much narrower, so continuation indents must shift
# left by the same amount (sentinel-less lines keep the project style as-is).
sub sentinel_width {
    my ($line) = @_;
    my $w = 0;
    $w += length($1) + length($2) while $line =~ /(\/\*X(?:\@[^*]*)?\*\/)([ \t]*)/g;
    return $w;
}

sub convert_block {
    my ($code, $own, $own_ids, $bases, $classreq, $header) = @_;

    # formatter may wrap a declaration right after the sentinel: glue label back
    $code =~ s{(/\*X(?:\@[^*]*)?\*/)\s*\n\s*}{$1 }g;
    # class constraint placeholder: private char, filled after tokenization
    $code =~ s{/\*XREQ\*/}{\x03}g;

    my @lines = split /\n/, $code, -1;
    my @out;
    my $carry = 0;    # removed width accumulated since the last statement end
    for my $i (0 .. $#lines) {
        my $line = $lines[$i];
        next if $line =~ /^\s*$/;           # separators are entity-based
        # left-shift a wrapped declaration's continuation by the invisible width
        if ($carry > 0 && $line =~ /^( {2,})(\S.*)$/) {
            my ($ind, $rest) = ($1, $2);
            my $cut = $carry > length($ind) - 1 ? length($ind) - 1 : $carry;
            $line = substr($ind, 0, length($ind) - $cut) . $rest;
        }
        if ($line =~ /^\s*\/\//) {          # brief comment (possibly wrapped)
            push @out, sprintf $CM_S, $line;
            $carry = 0;
            next;
        }
        # /*XREQ*/ grows into visible `requires ...` text; header lines end
        # with '{' so the delta never propagates to a continuation
        $carry = ($line =~ /[;{}]\s*$/) ? 0 : $carry + sentinel_width($line);
        if ($line =~ /^\}/) {               # closing brace
            pop @out while @out && $out[-1] eq "\x02";
            push @out, esc($line);
            # related-function declarations follow the brace: keep them apart
            push @out, "\x02"
              if defined $lines[ $i + 1 ] && $lines[ $i + 1 ] =~ /\S/;
            next;
        }
        push @out, tokenize_line($line, $own, $own_ids, $bases);
        # a member's declaration ends at the line terminating in ';'
        push @out, "\x02" if $line =~ /;\s*$/;
    }
    pop @out while @out && $out[-1] eq "\x02";    # no trailing blank line
    my $body = join("\n", @out);
    # glue the separator to the preceding line: entity + physical newline
    # renders as exactly one blank line (own line would make it two)
    $body =~ s/\n\x02/\x02/g;
    $body =~ s/\x02/&#10;/g;
    my $cr = defined $classreq ? $classreq : "";
    $body =~ s/\x03/$cr/g;
    return "$header\n\n$WRAP$body$ENDW";
}



sub tokenize_line {
    my ($line, $own, $own_ids, $bases) = @_;
    my $out = '';
    while ($line =~ /\G(
          \/\*X(?:\@([^*]*))?\*\/\s*($LABEL_RE)   # sentinel (+ target) + label
        | ([A-Za-z_~][A-Za-z_~0-9]*)   # identifier
        | <=>|<=>|==|!=|<=|>=|::|->|\+\+|--
        | ([0-9][0-9A-Za-z._]*)        # numeric literal
        | [<>=&|+\-*\/%^~!]            # single operator char
        | [^\w<>=&|+\-*\/%^~!\/]+      # other run
        | .                            # fallback
    )/gcx) {
        my ($tok, $sent_href, $sent_label, $id, $num) = ($1, $2, $3, $4, $5);
        if (defined $sent_label) {
            my $label = $sent_label;
            $label =~ s/\s+$//;
            if (defined $sent_href) {   # explicit target from tools/related.pl
                my $href = $sent_href;
                $href =~ s/%2A/*/g;
                $href =~ s{%2F}{/}g;
                $href =~ s/&/&amp;/g;
                $out .= '<a href="' . $href . '">' . esc($label) . '</a>';
                next;
            }
            my $href = resolve($label, $own_ids, undef, $bases);
            # nested-type declaration: own page?
            if (!$href && $types{$label} && $label ne $own) {
                $href = $types{$label};
                $href =~ s{/$}{} if 0;    # keep as-is (ends with /)
                $out .= '<a href="' . $href . '">' . esc($label) . '</a>';
                next;
            }
            if ($href) {
                $out .= '<a href="' . $href . '">' . esc($label) . '</a>';
            } else {
                $out .= esc($label);
            }
        }
        elsif (defined $id) {
            if ($KW{$id}) { $out .= sprintf $KW_S, $id }
            elsif ($types{$id} && $id ne $own) {
                $out .= '<a class=tr href="' . $types{$id} . '">' . $id . '</a>';
            }
            else { $out .= $id }
        }
        elsif (defined $num) { $out .= sprintf $NM_S, $num }
        elsif ($tok =~ /^(::|[<>=&])$/) { $out .= sprintf $OP_S, esc($tok) }
        else { $out .= esc($tok) }
    }
    return $out;
}

sub esc {
    my ($s) = @_;
    $s =~ s/&/&amp;/g;
    $s =~ s/</&lt;/g;
    $s =~ s/>/&gt;/g;
    return $s;
}
