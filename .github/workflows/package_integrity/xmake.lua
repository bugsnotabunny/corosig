add_rules("mode.release")

option("corosig-version")
    set_showmenu(true)
    set_description("Corosig git ref (branch or tag) to install")
option_end()

option("corosig-repo")
    set_showmenu(true)
    set_description("Corosig git repository url to download from")
option_end()

local version = get_config("corosig-version") or "master"
local repourl = get_config("corosig-repo") or "https://github.com/bugsnotabunny/corosig.git"

-- the package definition is taken from the very repository and ref under test. it must be declared at
-- the root scope: inside target() xmake refuses with "repositories() cannot be called in target()"
add_repositories("corosig-repo " .. repourl .. " " .. version)

-- packages/c/corosig pins its add_urls to upstream, so this thin wrapper re-points the source download
-- at the repository under test. everything else (deps, on_install, on_test) resolves through the base,
-- so the packaged definition itself is what runs
package("corosig-fork")
    set_base("corosig")
    set_urls(repourl)
package_end()

add_requires("corosig-fork " .. version)
