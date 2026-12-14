add_rules("mode.release")

option("corosig-version")
    set_showmenu(true)
    set_description("Corosig version to test against")
option_end()

local version = get_config("corosig-version") or "master"

add_repositories("corosig-repo https://github.com/bugsnotabunny/corosig.git " .. version)
add_requires("corosig " .. version)
