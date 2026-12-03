file(COPY "${source}/astap_cli.exe" "${source}/NOTICE.txt" "${source}/MPL-2.0.txt" DESTINATION "${dest}")
file(COPY "${source}/D80/" DESTINATION "${dest}/D80" FILES_MATCHING PATTERN "d80_*.1476")
file(COPY "${source}/catalog/" DESTINATION "${dest}/D05" FILES_MATCHING PATTERN "d05_*.1476")
