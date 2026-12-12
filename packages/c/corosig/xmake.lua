package("corosig")
    set_description("corosig - A signal handling library for C++20")
    set_homepage("https://github.com/bugsnotabunny/corosig")
    set_license("MIT")

    add_urls("https://github.com/bugsnotabunny/corosig.git")

    add_versions("v0.1.0", "v0.1.0")
    add_versions("v0.1.1", "v0.1.1")
    add_versions("v0.1.2", "v0.1.2")


    add_deps("boost", { configs = { filesystem = false } })

    on_install(function (package)
        import("package.tools.xmake").install(package, { tests = false, examples = false, benchmarks = false })
    end)

    on_test(function (package)
        assert(package:has_cxxincludes("corosig/Sighandler.hpp", {configs = {languages = "cxx20"}}))

        -- the snippet defines main(), so xmake compiles it verbatim and tryrun uses its exit code
        assert(package:check_cxxsnippets({test = [[
            #include "corosig/Coro.hpp"
            #include "corosig/Sighandler.hpp"
            #include "corosig/io/Stdio.hpp"
            #include "corosig/reactor/Reactor.hpp"

            #include <csignal>
            #include <cstdlib>
            #include <exception>

            namespace {

            bool sighandler_called = false;

            corosig::Fut<void> sighandler(corosig::Reactor &, int) noexcept {
              sighandler_called = true;
              return corosig::Fut<void>::make_ready(corosig::Ok{});
            }

            } // namespace

            int main(int, char **) {
              try {
                corosig::set_sighandler<1024 * 2, sighandler>(SIGFPE);
                ::raise(SIGFPE);
                return sighandler_called ? EXIT_SUCCESS : EXIT_FAILURE;
              } catch (std::exception const &) {
                return EXIT_FAILURE;
              }
            }
        ]]}, {tryrun = true, configs = {languages = "cxx20"}}))
    end)
