# Talking to mail servers. VMime is used only inside: the public headers do
# not include it, so the modules above (sync) are built and tested without it.
add_library(ec_net STATIC
    certificate_verifier.cpp
    imap_session.cpp
    vmime_support.cpp
)
target_include_directories(ec_net PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(ec_net
    PUBLIC ec_core
    PRIVATE ec_logging ec_warnings ec_vmime
)
if(NOT EXTERNAL_VMIME)
  # VMime is an ExternalProject: its headers exist only once it is installed
  add_dependencies(ec_net vmime)
endif()
