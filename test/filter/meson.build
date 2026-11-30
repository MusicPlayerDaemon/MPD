test(
  'TestFilter',
  executable(
    'TestFilter',
    'TestTwoFilters.cxx',
    'ChunkedFilter.cxx',
    'BufferingFilter.cxx',
    'PreparedPassFilter.cxx',
    include_directories: inc,
    dependencies: [
      filter_plugins_dep,
      gtest_dep,
    ],
  ),
  protocol: 'gtest',
)
