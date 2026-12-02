test_decoder_plugins_sources = [
  'DecoderUtil.cxx',
  'TestPcmDecoder.cxx',
]

test_decoder_plugins_deps = [
  gtest_dep,
  log_dep,
  decoder_glue_dep,
  input_glue_dep,
  archive_glue_dep,
]

if ffmpeg_dep.found()
  test_decoder_plugins_sources += [
    'FfmpegFixture.cxx',
    'TestFfmpegDecoder.cxx',
  ]
  test_decoder_plugins_deps += ffmpeg_dep
endif

test(
  'TestDecoderPlugins',
  executable(
    'TestDecoderPlugins',
    test_decoder_plugins_sources,
    include_directories: inc,
    dependencies: test_decoder_plugins_deps,
  ),
  protocol: 'gtest',
)
