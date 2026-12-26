{
  lib,
  stdenv,
  fetchFromGitHub,
  cmake,
  cxxopts,
  fmt,
  inja,
  nlohmann_json,
  spdlog,
}:

stdenv.mkDerivation (finalAttrs: {
  pname = "doxybook2";
  version = "1.5.0";

  src = fetchFromGitHub {
    owner = "matusnovak";
    repo = "doxybook2";
    tag = "v${finalAttrs.version}";
    hash = "sha256-J1jp4QSy3roa8SWsASeJlArRwKAdeYoSQcEOdsIDZL4=";
  };

  # Upstream resolves deps through CPM (network fetch) by default; with USE_CPM
  # unset the library uses find_package, but the CLI never finds cxxopts and the
  # version string comes from `git describe`, which fails without a .git dir.
  postPatch = ''
        substituteInPlace src/DoxybookCli/CMakeLists.txt \
          --replace-fail 'target_link_libraries(''${PROJECT_NAME} PUBLIC Doxybook2)' \
            'find_package(cxxopts CONFIG REQUIRED)
    target_link_libraries(''${PROJECT_NAME} PUBLIC Doxybook2 PRIVATE cxxopts::cxxopts)' \
          --replace-fail 'message(STATUS "-- Setting Doxybook version to: ''${VERSION}")' \
            'if(NOT VERSION)
      set(VERSION "v${finalAttrs.version}")
    endif()
    message(STATUS "-- Setting Doxybook version to: ''${VERSION}")'

    # Upstream template has an unbalanced paren that inja >= 3.4 rejects.
    substituteInPlace src/Doxybook/DefaultTemplates.cpp \
      --replace-fail '"|", "\\|"))}}' '"|", "\\|")}}'
  '';

  nativeBuildInputs = [ cmake ];

  buildInputs = [
    cxxopts
    fmt
    inja
    nlohmann_json
    spdlog
  ];

  cmakeFlags = [
    (lib.cmakeBool "USE_CPM" false)
    (lib.cmakeBool "DOXYBOOK_STATIC_STDLIB" false)
    (lib.cmakeBool "DOXYBOOK_TESTS" false)
  ];

  meta = {
    description = "Doxygen XML to Markdown (or JSON) converter for Hugo, MkDocs, GitBook and others";
    homepage = "https://github.com/matusnovak/doxybook2";
    license = lib.licenses.mit;
    mainProgram = "doxybook2";
    platforms = lib.platforms.unix;
  };
})
