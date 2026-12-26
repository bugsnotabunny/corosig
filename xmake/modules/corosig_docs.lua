-- Docs pipeline driver (xmake module; used by the docs / docs-serve tasks
-- in the root xmake.lua). Stages run sequentially with stamp-file based
-- incremental skips, mirroring the former doc/site/build.sh:
--
--   xml      doxygen + constexpr/requires patch passes -> $repo/build/xml
--   md       doxybook2 + md reshapers + guides         -> doc/site/build/api-raw
--   fmt      uvx clang-format-docs over every md       (in api-raw)
--   content  copy api-raw -> build/content, then free-index / file-tables /
--            classes-index / synopsize in place        -> build/content
--   site     hugo --minify                             -> doc/site/public
--
-- Freshness: a stage reruns when its stamp is older than the upstream stage
-- stamp or any watched source (headers, tools/*.pl, templates, configs).
-- Generated content lives in doc/site/build/content and is mounted as a
-- second content root by hugo.toml module mounts; content/api (root + Files
-- stubs) is hand-written and resolved first. Guides are DISCOVERED from
-- doc/<category>/<NN-name>.md by write_guides() — never listed by hand.

import("core.base.option")

local repo = os.projectdir()
local site = path.join(repo, "doc", "site")
local bld = path.join(site, "build")
local genc = path.join(bld, "content")
-- pristine doxybook2 output (post-format); the content stage works on a
-- fresh copy of this tree, so it can rerun idempotently
local rawc = path.join(bld, "api-raw")
local xmldir = path.join(repo, "build", "xml")
local apiprefix = "/corosig/api/classes/"
-- editing this driver must invalidate the stages it orchestrates
local function selffile()
    return path.join(repo, "xmake/modules/corosig_docs.lua")
end

local function stampfile(stage)
    return path.join(bld, "stamps", stage)
end

local function newest(items)
    local max = 0
    for _, item in ipairs(items) do
        local files = os.files(item)
        if #files == 0 and os.isfile(item) then
            files = {item}
        end
        for _, f in ipairs(files) do
            local mt = os.mtime(f)
            if mt and mt > max then
                max = mt
            end
        end
    end
    return max
end

local function stale(stage, upstream, ins)
    local st = stampfile(stage)
    if not os.isfile(st) then
        return true
    end
    local own = os.mtime(st)
    if newest(ins) > own then
        return true
    end
    if upstream and newest(upstream) > own then
        return true
    end
    return false
end

local function touch(stage)
    local st = stampfile(stage)
    os.mkdir(path.directory(st))
    local f = io.open(st, "w")
    f:write(os.date("%Y-%m-%d %H:%M:%S"))
    f:close()
end

local function have(tool)
    for dir in (os.getenv("PATH") or ""):gmatch("[^:]+") do
        if os.isfile(path.join(dir, tool)) then
            return true
        end
    end
    return false
end

local function need(...)
    for _, tool in ipairs({...}) do
        if not have(tool) then
            raise("%s not found on PATH — enter the devenv shell first: " ..
                  "devenv shell (profiles: dev or codestyle)", tool)
        end
    end
end

-- Doxygen keeps constexpr only as a memberdef attribute, which doxybook2
-- drops; surface it inside <definition>, verbatim data the templates read.
local function inject_constexpr()
    for _, x in ipairs(os.files(path.join(xmldir, "*.xml"))) do
        local out, cease, injected = {}, false, false
        for line in io.lines(x) do
            if line:find("<memberdef", 1, true) then
                cease = line:find('constexpr="yes"', 1, true) ~= nil
                injected = false
            end
            if cease and not injected and line:find("<definition>", 1, true) then
                line = (line:gsub("<definition>", "<definition>constexpr ", 1))
                injected = true
            end
            table.insert(out, line)
        end
        local f = io.open(x, "w")
        f:write(table.concat(out, "\n") .. "\n")
        f:close()
    end
end

-- guides are DISCOVERED from the article tree, never listed by hand:
-- doc/<category>/<NN-name>.md — the folder is the website category, the
-- numeric prefix (file-tree order) is the reading order. Output files drop
-- the prefix (underscores become dashes), relative .md links are rewritten
-- to match, and the section index (category-grouped card list, sidebar
-- excluded) is generated from what was found.
local function guide_subtitle(body)
    -- f:read("l") already consumed the H1's newline, so the first paragraph
    -- is missing its leading blank: restore a delimiter at the head
    body = (body:gsub("^\n", "\n\n"))
    for para in body:gmatch("\n\n(.-)\n\n") do
        if not para:match("^#") and not para:match("^```")
            and para:find("%S") then
            local s = para:gsub("!?%[([^%]]*)%]%([^%)]*%)", "%1")
            -- strip emphasis/backtick spans but NOT underscores: identifiers
            -- like `send_to` live in lead paragraphs and must survive
            s = s:gsub("[*`]", "")
            s = s:gsub("%s+", " ")
            -- first sentence when there is one, else the whole lead-in;
            -- always end with exactly one period
            s = s:match("^(.-%.%s)") or (s .. " ")
            s = s:gsub("[%s%.:;]+$", "") .. "."
            if #s > 180 then
                s = (s:sub(1, 180):match("^(.*)%s") or s:sub(1, 180))
                    :gsub("[%s%.:;]+$", "") .. "…"
            end
            return s
        end
    end
    return ""
end

local function copy_guide(src, dst, weight)
    local f = assert(io.open(src))
    local first = f:read("l")
    local title = (first or ""):gsub("^#%s+", "")
    local body = f:read("a") or ""
    f:close()
    local subtitle = guide_subtitle(body)
    -- links written against the numeric filenames (github-correct) lose the
    -- prefix here, matching the renamed site files
    body = body:gsub("(%])%((%d+)%-", "%1(")
    local o = assert(io.open(dst, "w"))
    o:write(string.format("---\ntitle: %q\ntype: docs\n", title))
    if weight then
        o:write(string.format("weight: %d\n", weight))
    end
    o:write("---\n")
    o:write(body)
    o:close()
    return title, subtitle
end

local function cap_first(s)
    return (s:gsub("^%l", string.upper))
end

-- generated guides-index card icons, keyed by lowercased stem, mirroring
-- the hand-maintained landing grid in doc/site/content/_index.md
local GUIDE_ICONS = {
    ["getting-started"] = "play",
    ["building-blocks"] = "cube",
    ["cancellation"] = "scissors",
    ["io"] = "selector",
    ["socket-addresses"] = "globe",
    ["joining-coroutines"] = "link",
}

local function write_guides(destroot)
    local cats, order = {}, {}
    local files = os.files(path.join(repo, "doc/*/*.md"))
    table.sort(files)
    for _, src in ipairs(files) do
        local cat, file = src:match("/doc/([^/]+)/([^/]+)%.md$")
        if cat and cat ~= "site" then
            local num, stem = file:match("^(%d+)%-(.+)$")
            stem = (stem or file):gsub("_", "-")
            os.mkdir(path.join(destroot, cat))
            local title, subtitle = copy_guide(
                src, path.join(destroot, cat, stem .. ".md"),
                num and tonumber(num) or nil)
            if not cats[cat] then
                cats[cat] = {}
                table.insert(order, cat)
            end
            -- hugo lowercases url slugs by default (04-IO.md -> /io/), so
            -- card links must be lowercased too
            table.insert(cats[cat], {link = (cat .. "/" .. stem .. "/"):lower(),
                                     title = title, subtitle = subtitle,
                                     icon = GUIDE_ICONS[stem:lower()] or "book-open"})
        end
    end
    assert(#order > 0, "no articles found under doc/*/ (excluding site/)")
    local o = assert(io.open(path.join(destroot, "_index.md"), "w"))
    o:write("---\ntitle: Guides\ntype: docs\nsidebar:\n  exclude: true\n---\n\n")
    o:write("Hand-written articles on how corosig thinks. The API reference\n")
    o:write("covers signatures; these cover the crash-handler model behind them.\n")
    for _, cat in ipairs(order) do
        o:write("\n## " .. cap_first(cat) .. "\n\n{{< cards >}}\n")
        for _, g in ipairs(cats[cat]) do
            o:write(string.format(
                '{{< card link=%q title=%q icon=%q subtitle=%q >}}\n',
                g.link, g.title, g.icon, g.subtitle))
        end
        o:write("{{< /cards >}}\n")
    end
    o:close()
    return order, cats
end

-- markdown links inside ```cpp fences: goldmark renders them literally and
-- clang-format mangles them; flatten them away
local FLATTEN = [==[
    s{^```cpp\n.*?\n```$}{
        my $f = $&;
        1 while $f =~ s{\[([^\]]*)\]\([^)]*\)}{$1}g;
        $f;
    }gsme;
]==]

local function stage_xml()
    need("doxygen", "perl")
    if not stale("xml", nil, {
        path.join(repo, "doxyfile"),
        path.join(repo, "include/**.hpp"),
        path.join(site, "tools/inject-requires.pl"), selffile(),
    }) then
        print("  docs:xml up to date")
        return
    end
    -- doxygen does not clean its XML dir; stale files leak into the site
    os.tryrm(xmldir)
    os.vrunv("doxygen", {"doxyfile"}, {curdir = repo})
    inject_constexpr()
    os.vrunv("perl", {path.join(site, "tools/inject-requires.pl"), xmldir})
    touch("xml")
end

local function stage_md()
    need("doxybook2", "perl")
    if os.isdir(rawc) and not stale("md", {stampfile("xml")}, {
        path.join(xmldir, "*.xml"),
        path.join(site, "templates/*.tmpl"),
        path.join(site, "doxybook.json"),
        path.join(site, "tools/concepts.pl"), selffile(),
        path.join(site, "tools/highlight-refs.pl"),
        path.join(site, "tools/related.pl"),
        path.join(site, "tools/file-tables.pl"),
        path.join(repo, "doc/*/*.md"),
    }) then
        print("  docs:md up to date")
        return
    end
    os.tryrm(rawc)
    -- doxybook2's createDirectory is non-recursive
    os.mkdir(path.join(rawc, "api"))
    os.vrunv("doxybook2", {
              "--input", xmldir,
              "--output", path.join(rawc, "api"),
              "--config", path.join(site, "doxybook.json"),
              "--templates", path.join(site, "templates")})
    -- hand-written stubs in content/ own these paths (dual content roots)
    os.tryrm(path.join(rawc, "api/_index.md"))
    os.tryrm(path.join(rawc, "api/Files/_index.md"))

    for _, f in ipairs(os.files(path.join(rawc, "api/**.md"))) do
        os.vrunv("perl", {"-i", "-0777", "-pe", FLATTEN, f})
    end
    os.mkdir(path.join(rawc, "api/Concepts"))
    os.vrunv("perl", {path.join(site, "tools/concepts.pl"),
              xmldir, path.join(rawc, "api/Concepts/_index.md")})
    os.vrunv("perl", {path.join(site, "tools/highlight-refs.pl"),
              path.join(rawc, "api"), path.join(rawc, "api/Classes"),
              apiprefix})
    os.vrunv("perl", {path.join(site, "tools/related.pl"),
              path.join(rawc, "api"), xmldir})
    os.vrunv("perl", {path.join(site, "tools/file-tables.pl"),
              path.join(rawc, "api/Files")})

    write_guides(path.join(rawc, "guides"))
    touch("md")
end

-- Hugo sorts explicitly-weighted section pages before unweighted siblings,
-- so ALL api sections must declare a weight for ordering to apply (the
-- static Files stub carries weight 7 in content/; generated siblings are
-- stamped in stage_content). Idempotent: existing weight lines are replaced,
-- never duplicated (duplicate YAML keys make hugo fail).
local function set_weight(f, w)
    if not os.isfile(f) then
        return
    end
    local fh = assert(io.open(f))
    local s = fh:read("a")
    fh:close()
    local fm, after = s:match("^%-%-%-\n(.-%-%-%-\n)(.*)$")
    if not fm then
        return
    end
    fm = (fm:gsub("\nweight: %d+", ""))
    if not fm:find("type: docs", 1, true) then
        fm = fm .. "type: docs\n"
    end
    fm = (fm:gsub("(type: docs)", "%1\nweight: " .. w))
    local out = assert(io.open(f, "w"))
    out:write("---\n" .. fm .. after)
    out:close()
end

local function stage_fmt()
    need("uvx")
    if os.isdir(rawc) and not stale("fmt", {stampfile("md")}, {
        path.join(repo, ".clang-format"),
    }) then
        print("  docs:fmt up to date")
        return
    end
    -- clang-format-docs hands clang-format a temp path, so --style=file
    -- would silently fall back to LLVM defaults; name the config.
    -- Best effort: uvx cold-cache download races make a fraction of the
    -- per-file invocations fail on first run, so runjobs errors must not
    -- abort the build -- {try = true} takes the exit code and the failures
    -- are only reported. NOTE for pattern authors: the file count print is
    -- deliberate -- a glob that matches nothing ('%.md' once did) silently
    -- disabled ALL formatting for months.
    local files = table.join(os.files(path.join(site, "content/**.md")),
                             os.files(path.join(rawc, "**.md")))
    print(string.format("  docs:fmt formatting %d files " ..
        "(uvx clang-format-docs, may fetch first run)", #files))
    local ok = #files > 0
    if #files == 0 then
        print("  docs:fmt WARNING: no markdown matched, nothing was formatted!")
    else
        local runjobs = import("async.runjobs")
        local stylearg = "--style=file:" .. path.join(repo, ".clang-format")
        local failed = 0
        runjobs("docs.fmt", function(index)
            local code = os.execv("uvx",
                {"clang-format-docs", stylearg, files[index]},
                {try = true})
            if code ~= 0 then
                failed = failed + 1
            end
        end, {total = #files, comax = import("core.base.cpu").number(),
              waiting_indicator = true})
        ok = failed == 0
        if not ok then
            print(string.format("  docs:fmt WARNING: %d/%d files failed " ..
                "(uvx cache race? rerun 'xmake docs' to retry them)",
                failed, #files))
        end
    end
    -- only stamp when everything formatted: an unstamped failure makes the
    -- next run retry the whole pass (and drags stage_content along, which
    -- is exactly what stale transposed fences want)
    if ok then
        touch("fmt")
    end
end

local function stage_content()
    need("perl")
    if os.isdir(genc) and not stale("content", {stampfile("fmt")}, {
        path.join(site, "tools/free-index.pl"), selffile(),
        path.join(site, "tools/synopsize.pl"),
        path.join(site, "tools/classes-index.pl"),
    }) then
        print("  docs:content up to date")
        return
    end
    -- content tools mutate in place: always start from the pristine
    -- formatted tree so this stage is idempotent
    os.tryrm(genc)
    os.vcp(rawc, genc)
    for _, spec in ipairs({
        {"Functions", "function"},
        {"Variables", "variable"},
        {"Aliases", "using,typedef"},
    }) do
        local dir = path.join(genc, "api", spec[1])
        os.mkdir(dir)
        os.vrunv("perl", {path.join(site, "tools/free-index.pl"),
                  path.join(genc, "api/Namespaces"),
                  spec[1], spec[2], path.join(dir, "_index.md")})
    end
    os.vrunv("perl", {path.join(site, "tools/file-tables.pl"),
              path.join(genc, "api/Namespaces")})
    -- Classes folder index: doxybook2's nested bullet tree -> the same
    -- Declaration|Description tables, name-only rows (2026-12-26)
    os.vrunv("perl", {path.join(site, "tools/classes-index.pl"),
              path.join(genc, "api/Classes/_index.md")})
    os.vrunv("perl", {path.join(site, "tools/synopsize.pl"),
              path.join(genc, "api"), apiprefix, xmldir})
    local order = {"Aliases", "Classes", "Concepts", "Functions", "Namespaces", "Variables"}
    for w, d in ipairs(order) do
        set_weight(path.join(genc, "api", d, "_index.md"), w)
    end
    touch("content")
end

local function stage_site(dest)
    need("hugo")
    -- ~2s: always rebuild hugo; it watches nothing of this pipeline itself.
    -- execv (not vrunv): the sandbox vrunv buffers child stdout, hiding hugo's
    -- summary; as the final call, handing the process over is exactly right.
    local args = {"--minify", "--cleanDestinationDir"}
    if dest then
        table.join2(args, {"-d", dest})
    end
    print("hugo " .. table.concat(args, " "))
    os.cd(site)
    os.execv("hugo", args)
end

function build(dest)
    stage_xml()
    stage_md()
    stage_fmt()
    stage_content()
    stage_site(dest)
end

function serve(args)
    stage_xml()
    stage_md()
    stage_fmt()
    stage_content()
    need("hugo")
    args = table.join({"server", "--minify"}, args or {})
    print("starting hugo " .. table.concat(args, " ") .. " (Ctrl-C stops it)")
    os.cd(site)
    os.execv("hugo", args)
end

-- entry point invoked by the docs / docs-serve tasks as
-- `xmake lua xmake/modules/corosig_docs.lua main`; mode and payload come
-- from DOCS_MODE / DOCS_DEST / DOCS_ARGS. Errors raised in this sandbox
-- already print with a traceback and exit nonzero (no pcall here).
function main()
    local mode = os.getenv("DOCS_MODE")
    if mode == "build" then
        local dest = os.getenv("DOCS_DEST")
        build(dest ~= nil and dest ~= "" and dest or nil)
    elseif mode == "serve" then
        local args = {}
        for a in (os.getenv("DOCS_ARGS") or ""):gmatch("%S+") do
            table.insert(args, a)
        end
        serve(args)
    else
        raise("unknown DOCS_MODE: " .. tostring(mode))
    end
end
