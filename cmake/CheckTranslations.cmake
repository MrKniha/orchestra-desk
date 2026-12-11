# ctest i18n.Complete: runs lupdate on a copy of the Slovak .ts and fails on any new or unfinished text.
file(MAKE_DIRECTORY "${OUT}")
file(COPY "${ROOT}/i18n/orchestra-desk_sk.ts" DESTINATION "${OUT}")
execute_process(
  COMMAND "${LUPDATE}" -no-obsolete -locations none -I "${ROOT}/include" -I "${ROOT}/src/app"
          "${ROOT}/src" "${ROOT}/include" -source-language en -target-language sk -ts "${OUT}/orchestra-desk_sk.ts"
  RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
if(NOT rc EQUAL 0)
  message(FATAL_ERROR "lupdate failed (${rc})")
endif()
file(STRINGS "${OUT}/orchestra-desk_sk.ts" unfinished REGEX "type=\"unfinished\"")
list(LENGTH unfinished count)
if(count GREATER 0)
  message(FATAL_ERROR "${count} UI text(s) have no Slovak translation. Run the od_lupdate target and translate "
                      "i18n/orchestra-desk_sk.ts.")
endif()
message(STATUS "All UI texts are translated.")
