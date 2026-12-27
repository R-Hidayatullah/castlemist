cmake_minimum_required(VERSION 3.21)

# Explicit setup step for clean checkouts. Keep configuration offline.
set(archive "${CMAKE_CURRENT_LIST_DIR}/../build/tinyxml2-11.0.0.tar.gz")
file(DOWNLOAD
    "https://codeload.github.com/leethomason/tinyxml2/tar.gz/refs/tags/11.0.0"
    "${archive}" TLS_VERIFY ON
    EXPECTED_HASH SHA256=5556deb5081fb246ee92afae73efd943c889cef0cafea92b0b82422d6a18f289)
file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${CMAKE_CURRENT_LIST_DIR}/../external"
    PATTERNS tinyxml2-11.0.0/tinyxml2.cpp tinyxml2-11.0.0/tinyxml2.h tinyxml2-11.0.0/LICENSE.txt)
