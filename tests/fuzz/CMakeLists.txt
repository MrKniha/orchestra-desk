# libFuzzer targets (spec 13.7). Run: ./od_fuzz_sse -max_total_time=60 <corpus-dir> tests/fuzz/corpus/sse
foreach(name sse ndjson provider_stream jsonrpc skillmd odproj_manifest)
  add_executable(od_fuzz_${name} fuzz_${name}.cpp)
  target_link_libraries(od_fuzz_${name} PRIVATE od::infra od::options)
  target_link_options(od_fuzz_${name} PRIVATE -fsanitize=fuzzer)
endforeach()
