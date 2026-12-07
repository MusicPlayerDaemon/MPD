if libavutil_dep.found()
  openssl_dep = dependency('', required: false)
  subdir_done()
endif

openssl_dep = dependency('libcrypto', version: '>= 3.0.0', required: get_option('qobuz'))
if not openssl_dep.found()
  subdir_done()
endif

openssl = static_library(
  'openssl',
  'MD5.cxx',
  include_directories: inc,
  dependencies: [
    openssl_dep,
  ],
)

openssl_dep = declare_dependency(
  link_with: openssl,
  dependencies: [
    openssl_dep,
  ],
)
