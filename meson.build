project('AdsLib', 'cpp',
  version : '0.1',
  default_options : [
    'buildtype=release',
    'warning_level=3',
    'werror=true',
    'b_pie=true',
  ]
)

# some hardening options
add_project_arguments('-D_FORTIFY_SOURCE=2', language: 'cpp')
add_project_arguments(get_option('default_loglevel'), language: 'cpp')

# Secure ADS needs OpenSSL 3
tls_dep = dependency('openssl',
  version: '>=3.0',
  required: get_option('tls'),
)
tls_enabled = tls_dep.found()
if tls_enabled
  add_project_arguments('-DBHF_ADS_TLS', language: 'cpp')
endif
summary('Secure ADS (TLS)', tls_enabled, bool_yn: true)

common_files = files([
  'AdsLib/AdsDef.cpp',
  'AdsLib/AdsDevice.cpp',
  'AdsLib/AdsFile.cpp',
  'AdsLib/AdsLib.cpp',
  'AdsLib/ECatAccess.cpp',
  'AdsLib/Frame.cpp',
  'AdsLib/LicenseAccess.cpp',
  'AdsLib/Log.cpp',
  'AdsLib/MasterDcStatAccess.cpp',
  'AdsLib/RTimeAccess.cpp',
  'AdsLib/RegistryAccess.cpp',
  'AdsLib/RouterAccess.cpp',
  'AdsLib/Sockets.cpp',
  'AdsLib/SymbolAccess.cpp',
  'AdsLib/SysServAccess.cpp',
  'AdsLib/bhf/ParameterList.cpp',
])

router_files = files([
  'AdsLib/standalone/AdsLib.cpp',
  'AdsLib/standalone/AmsConnection.cpp',
  'AdsLib/standalone/AmsNetId.cpp',
  'AdsLib/standalone/AmsPort.cpp',
  'AdsLib/standalone/AmsRouter.cpp',
  'AdsLib/standalone/AmsSocket.cpp',
  'AdsLib/standalone/NotificationDispatcher.cpp',
])
if tls_enabled
  router_files += files('AdsLib/standalone/TlsSocket.cpp')
endif

install_headers(
  'AdsLib/AdsDef.h',
  'AdsLib/AdsDevice.h',
  'AdsLib/AdsException.h',
  'AdsLib/AdsFile.h',
  'AdsLib/AdsLib.h',
  'AdsLib/AdsNotification.h',
  'AdsLib/AdsNotificationOOI.h',
  'AdsLib/AdsVariable.h',
  'AdsLib/AmsConnection.h',
  'AdsLib/AmsHeader.h',
  'AdsLib/AmsPort.h',
  'AdsLib/AmsRouter.h',
  'AdsLib/AmsSocket.h',
  'AdsLib/ECatAccess.h',
  'AdsLib/Frame.h',
  'AdsLib/GatewayConfig.h',
  'AdsLib/LicenseAccess.h',
  'AdsLib/Log.h',
  'AdsLib/MasterDcStatAccess.h',
  'AdsLib/NotificationDispatcher.h',
  'AdsLib/RTimeAccess.h',
  'AdsLib/RegistryAccess.h',
  'AdsLib/RingBuffer.h',
  'AdsLib/Router.h',
  'AdsLib/RouterAccess.h',
  'AdsLib/Semaphore.h',
  'AdsLib/Sockets.h',
  'AdsLib/SymbolAccess.h',
  'AdsLib/TlsConfig.h',
  'AdsLib/wrap_endian.h',
  'AdsLib/wrap_registry.h',
  'AdsLib/wrap_socket.h',
  subdir: 'AdsLib'
)

install_headers(
  'AdsLib/bhf/ParameterList.h',
  'AdsLib/bhf/StringToInteger.h',
  'AdsLib/bhf/WindowsQuirks.h',
  'AdsLib/bhf/wrap_filesystem.h',
  subdir: 'AdsLib/bhf'
)

install_headers(
  'AdsLib/standalone/AdsDef.h',
  'AdsLib/standalone/AdsLib.h',
  subdir: 'AdsLib/standalone'
)

install_headers(
  'AdsLib/TwinCAT/AdsDef.h',
  'AdsLib/TwinCAT/AdsLib.h',
  subdir: 'AdsLib/TwinCAT'
)

inc = include_directories([
  'AdsLib',
  'tools',
])

libs = [
  meson.get_compiler('cpp').find_library('ws2_32', required: false),
  dependency('threads'),
]
if tls_enabled
  libs += tls_dep
endif

adslib = static_library('AdsLib',
  [common_files, router_files],
  include_directories: inc,
  install: true,
  dependencies: libs,
)

adslib_so = shared_library('AdsLib',
  [common_files, router_files],
  cpp_args: [
    '-DBHF_ADS_EXPORT_C',
    '-DBHF_ADS_USE_TWINCAT_ORDER',
  ],
  include_directories: inc,
  install: true,
  dependencies: libs,
)

install_libs = [ adslib, adslib_so ]

adslib_dep = declare_dependency(
  include_directories : inc,
  link_with: adslib,
)

adslibtest = executable('AdsLibTest',
  'AdsLibTest/main.cpp',
  include_directories: inc,
  dependencies: libs,
  link_with: adslib,
)

# Unlike AdsLibTest these need no ads-server, so they can run anywhere,
# including the cross compiled builds.
adslibunittest = executable('AdsLibUnitTest',
  'AdsLibUnitTest/main.cpp',
  include_directories: inc,
  dependencies: libs,
  link_with: adslib,
)

test('unit', adslibunittest)

# Link the symbol tests separately so they can supply an in-memory AdsDevice.
signed_symbols = executable('SignedSymbols',
  'AdsLibUnitTest/SignedSymbols.cpp',
  dependencies: adslib_dep,
)
test('signed symbols', signed_symbols)

adslibooitest = executable('AdsLibOOITest',
  'AdsLibOOITest/main.cpp',
  include_directories: inc,
  dependencies: libs,
  link_with: adslib,
)

adstest_files = files([
  'AdsTest/RegistryAccessTest.cpp',
  'AdsTest/main.cpp',
])

adstest = executable('AdsTest',
  adstest_files,
  include_directories: inc,
  dependencies: libs,
  link_with: adslib,
)

adstool = executable('adstool',
  'AdsTool/main.cpp',
  include_directories: inc,
  dependencies: libs,
  link_with: adslib,
)

if get_option('tcadsdll_include') != ''
  tcadslib = static_library('TcAdsLib',
    [common_files, 'AdsLib/TwinCAT/AdsLib.cpp'],
    cpp_args: '-DUSE_TWINCAT_ROUTER',
    include_directories: [
      get_option('tcadsdll_include'),
      inc,
    ],
    install: true,
  )
  install_libs += [ tcadslib ]

  tcadsdll_deps = [
      meson.get_compiler('cpp').find_library('TcAdsDll', dirs: get_option('tcadsdll_lib')),
      libs,
  ]

  tcadstool = executable('tcadstool',
    'AdsTool/main.cpp',
    cpp_args: '-DUSE_TWINCAT_ROUTER',
    include_directories: [
      get_option('tcadsdll_include'),
      inc,
    ],
    dependencies: [
      tcadsdll_deps
    ],
    link_with: tcadslib,
  )

  tcadstest = executable('tcAdsTest',
    adstest_files,
    cpp_args: '-DUSE_TWINCAT_ROUTER',
    include_directories: [
      get_option('tcadsdll_include'),
      inc,
    ],
    dependencies: [
      tcadsdll_deps
    ],
    link_with: tcadslib,
  )
endif

pkg = import('pkgconfig')
pkg.generate(
  name: 'AdsLib',
  description: 'Static library for AdsLib',
  filebase: 'AdsLib',
  subdirs: 'AdsLib',
  libraries: install_libs,
  version: meson.project_version(),
)

