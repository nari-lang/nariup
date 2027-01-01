project('nariup', 'cpp',
  version: '0.1.0-dev',
  default_options: ['cpp_std=c++20', 'warning_level=2'])

cpp = meson.get_compiler('cpp')
if cpp.get_id() != 'msvc'
  # nariup never throws or uses RTTI (error_code style throughout);
  # dropping EH/RTTI/unwind tables shrinks the binary by ~33 KB
  # (measured: -Os+LTO 109.6 KB -> 97.3 KB with -Oz and no unwind
  # tables). -Oz needs GCC 14+; has_argument falls back gracefully.
  foreach flag : ['-fno-exceptions', '-fno-rtti', '-fno-asynchronous-unwind-tables', '-fno-unwind-tables', '-Oz']
    if cpp.has_argument(flag)
      add_project_arguments(flag, language: 'cpp')
    endif
  endforeach
endif

inc = include_directories('src')

if host_machine.system() == 'darwin'
  # Use Apple's SDK headers and system libraries. Homebrew's curl brings
  # a large dependency tree and may require source builds on Intel Macs.
  curl_dep = cpp.find_library('curl')
  zlib_dep = cpp.find_library('z')
else
  curl_dep = dependency('libcurl')
  zlib_dep = dependency('zlib')
endif

sources = files(
  'src/platform.cpp',
  'src/manifest.cpp',
  'src/checksum.cpp',
  'src/fetch.cpp',
  'src/extract.cpp',
  'src/llvm.cpp',
  'src/cli.cpp',
  'src/pathmgr.cpp',
  'src/selfinstall.cpp',
  'src/install.cpp',
  'src/status.cpp',
  'src/uninstall.cpp',
  'src/menu.cpp',
)

add_project_arguments('-DNARIUP_VERSION="' + meson.project_version() + '"', language: 'cpp')

executable('nariup',
  sources + files('src/main.cpp'),
  include_directories: inc,
  dependencies: [curl_dep, zlib_dep])

test_exe = executable('nariup-tests',
  sources + files('tests/run_tests.cpp'),
  include_directories: inc,
  dependencies: [curl_dep, zlib_dep])
test('unit', test_exe)

# After every (re)configure - including editor-driven meson runs that
# bypass build.sh - mirror this build dir's compile_commands.json one
# level up (e.g. build/release/ -> build/), which is the single
# CompilationDatabase .clangd points at. Latest configure wins.
cp_prog = find_program('cp', required: false)
if cp_prog.found()
  meson.add_postconf_script(cp_prog,
    meson.current_build_dir() / 'compile_commands.json',
    meson.current_build_dir() / '..' / 'compile_commands.json')
endif
