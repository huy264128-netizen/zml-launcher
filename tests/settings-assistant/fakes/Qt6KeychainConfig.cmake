# Test-only Qt6Keychain package. Select its directory explicitly in an isolated
# build. These tests exercise the async job API without a desktop session.
if(NOT TARGET Qt6Keychain::Qt6Keychain)
    add_library(local_fake_store STATIC "${CMAKE_CURRENT_LIST_DIR}/qt6keychain/keychain.h")
    target_link_libraries(local_fake_store PUBLIC Qt6::Core)
    target_include_directories(local_fake_store PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
    set_target_properties(local_fake_store PROPERTIES AUTOMOC ON LINKER_LANGUAGE CXX)
    add_library(Qt6Keychain::Qt6Keychain ALIAS local_fake_store)
endif()
set(Qt6Keychain_FOUND TRUE)
