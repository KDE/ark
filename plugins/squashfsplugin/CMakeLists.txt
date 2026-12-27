set(kerfuffle_squashfs_SRCS squashfsplugin.cpp squashfsplugin.h)

ecm_qt_declare_logging_category(kerfuffle_squashfs_SRCS
                                HEADER ark_debug.h
                                IDENTIFIER ARK_LOG
                                CATEGORY_NAME ark.squashfs DESCRIPTION "Ark SquashFS plugin" EXPORT ARK)

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/kerfuffle_squashfs.json.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/kerfuffle_squashfs.json)

kerfuffle_parse_json_mimetypes(${CMAKE_CURRENT_BINARY_DIR}/kerfuffle_squashfs.json)
set(SUPPORTED_ARK_MIMETYPES "${SUPPORTED_ARK_MIMETYPES}${PLUGIN_SUPPORTED_MIMETYPES}" PARENT_SCOPE)

kerfuffle_add_plugin(kerfuffle_squashfs ${kerfuffle_squashfs_SRCS})
target_link_libraries(kerfuffle_squashfs LibSquashFS::LibSquashFS)

set(INSTALLED_KERFUFFLE_PLUGINS "${INSTALLED_KERFUFFLE_PLUGINS}kerfuffle_squashfs;" PARENT_SCOPE)
