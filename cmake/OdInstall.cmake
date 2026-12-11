# Install rules and CPack (spec 14, ADR-0017).
#   Windows: MSI (WiX), Qt deployed with windeployqt, vcpkg DLLs copied by the vcpkg toolchain.
#   macOS:   .app bundle with macdeployqt, DMG (DragNDrop). Signing and notarisation run in CI (ci.yml).
#   Linux:   .deb with Qt bundled under /opt/orchestra-desk; the AppImage is made from the same install tree
#            by linuxdeploy (packaging/linux/make-appimage.sh) with OD_BUNDLE_QT=OFF.
include(GNUInstallDirs)

set(OD_PACKAGING_DIR "${CMAKE_SOURCE_DIR}/packaging")
if(WIN32 OR APPLE)
  set(_od_bundle_default ON)
else()
  set(_od_bundle_default OFF)
endif()
option(OD_BUNDLE_QT "Copy Qt libraries and plugins into the install tree" ${_od_bundle_default})

install(TARGETS orchestra_desk
  BUNDLE DESTINATION .
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(UNIX AND NOT APPLE)
  # A prefix under /opt (the .deb) still puts the launcher, menu entry and icons where the desktop finds them.
  if(CMAKE_INSTALL_PREFIX MATCHES "^/opt/")
    set(_od_share "/usr/share")
    set(OD_DESKTOP_EXEC "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/${OD_APP_ID}")
    install(CODE "
      file(MAKE_DIRECTORY \"\$ENV{DESTDIR}/usr/bin\")
      file(CREATE_LINK \"${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/${OD_APP_ID}\"
           \"\$ENV{DESTDIR}/usr/bin/${OD_APP_ID}\" SYMBOLIC)")
  else()
    set(_od_share "${CMAKE_INSTALL_DATADIR}")
    set(OD_DESKTOP_EXEC "${OD_APP_ID}")
  endif()
  configure_file("${OD_PACKAGING_DIR}/linux/orchestra-desk.desktop.in"
                 "${CMAKE_BINARY_DIR}/packaging/${OD_APP_ID}.desktop" @ONLY)
  install(FILES "${CMAKE_BINARY_DIR}/packaging/${OD_APP_ID}.desktop" DESTINATION "${_od_share}/applications")
  install(FILES "${OD_PACKAGING_DIR}/linux/app.orchestradesk.metainfo.xml" DESTINATION "${_od_share}/metainfo")
  foreach(_size 16 24 32 48 64 128 256 512)
    install(FILES "${OD_PACKAGING_DIR}/icons/orchestra-desk-${_size}.png"
            DESTINATION "${_od_share}/icons/hicolor/${_size}x${_size}/apps" RENAME "${OD_APP_ID}.png")
  endforeach()
  if(OD_BUNDLE_QT)
    set_target_properties(orchestra_desk PROPERTIES INSTALL_RPATH "\$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
  endif()
endif()

if(OD_BUNDLE_QT)
  if(Qt6_VERSION VERSION_LESS 6.5)
    message(FATAL_ERROR "OD_BUNDLE_QT needs Qt 6.5 or newer (qt_generate_deploy_app_script)")
  endif()
  qt_generate_deploy_app_script(TARGET orchestra_desk OUTPUT_SCRIPT _od_deploy_script)
  install(SCRIPT "${_od_deploy_script}")
endif()

set(CPACK_PACKAGE_NAME "${OD_APP_ID}")
set(CPACK_PACKAGE_VENDOR "Orchestra Desk")
set(CPACK_PACKAGE_CONTACT "Orchestra Desk <noreply@orchestra-desk.app>")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "${OD_APP_NAME}")
set(CPACK_PACKAGE_EXECUTABLES "${OD_APP_ID}" "${OD_APP_NAME}")
set(CPACK_RESOURCE_FILE_LICENSE "${OD_PACKAGING_DIR}/LICENSE.txt")
# Signs what goes into the package when the CI secrets are present (packaging/sign.cmake).
set(CPACK_PRE_BUILD_SCRIPTS "${OD_PACKAGING_DIR}/sign.cmake")
set(CPACK_OD_PACKAGING_DIR "${OD_PACKAGING_DIR}")
set(CPACK_PACKAGE_FILE_NAME "${OD_APP_ID}-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_STRIP_FILES ON)

if(WIN32)
  set(CPACK_GENERATOR "WIX;ZIP")
  # Never change: Windows uses it to upgrade an older install in place.
  set(CPACK_WIX_UPGRADE_GUID "6B0F5E7A-3C1D-4E8B-9A42-0D6E5C7B8F31")
  set(CPACK_WIX_PRODUCT_ICON "${OD_PACKAGING_DIR}/icons/orchestra-desk.ico")
  set(CPACK_WIX_PROGRAM_MENU_FOLDER "${OD_APP_NAME}")
  # Per-machine by default; "msiexec /i <msi> MSIINSTALLPERUSER=1 ALLUSERS=2" installs for the current user only.
  set(CPACK_WIX_PROPERTY_ALLUSERS "2")
  set(CPACK_WIX_PROPERTY_ARPURLINFOABOUT "https://github.com/MrKniha/orchestra-desk")
elseif(APPLE)
  set(CPACK_GENERATOR "DragNDrop")
  set(CPACK_DMG_VOLUME_NAME "${OD_APP_NAME}")
else()
  set(CPACK_GENERATOR "DEB")
  set(CPACK_PACKAGING_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")
  set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
  set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
  set(CPACK_DEBIAN_PACKAGE_HOMEPAGE "https://github.com/MrKniha/orchestra-desk")
  # Qt comes inside the package; these are the system libraries it and the sandbox need (spec 14.3, ADR-0009).
  set(CPACK_DEBIAN_PACKAGE_DEPENDS
      "libc6 (>= 2.35), libstdc++6, libgl1, libegl1, libfontconfig1, libfreetype6, libglib2.0-0, libdbus-1-3, \
libxkbcommon0, libxkbcommon-x11-0, libxcb-cursor0, libxcb-icccm4, libxcb-keysyms1, libxcb-shape0, libxcb-xinerama0, \
libxcb-randr0, libxcb-render-util0, libxcb-image0, libsecret-1-0, libssl3 | libssl3t64, bubblewrap")
endif()
include(CPack)
