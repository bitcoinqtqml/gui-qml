# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.

cmake_minimum_required(VERSION 3.22)

# Tests for the QML/Qt6 app

find_package(Qt 6.2 MODULE REQUIRED COMPONENTS Core Gui Network Test Qml Quick QuickTest Widgets)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

add_test(NAME qml_scenario_runner
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/functional/test_qml_scenarios.py
)

add_test(NAME bitcoinqml_process_checks
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/functional/test_qml_process_checks.py
)

add_test(NAME bitcoinqml_cache_policy_checks
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/functional/test_qml_cache_policy.py
)

add_test(NAME bitcoinqml_test_directory_checks
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/functional/test_qml_test_directories.py
)

add_executable(bitcoinqml_bootstrap_tests
  test_bootstrap.cpp
  ../qml/strand.cpp
  ../qml/threadpool.cpp
  ../qml/quithandler.h
)
target_include_directories(bitcoinqml_bootstrap_tests PRIVATE ..)
target_link_libraries(bitcoinqml_bootstrap_tests PRIVATE sanitize_interface Qt6::Widgets Qt6::Quick Qt6::Test)
add_test(NAME bitcoinqml_bootstrap_tests COMMAND bitcoinqml_bootstrap_tests -platform minimal)
set_tests_properties(bitcoinqml_bootstrap_tests PROPERTIES TIMEOUT 30)

add_executable(bitcoinqml_unit_tests
  test_unit_tests_main.cpp
  test_asynctask.cpp
  test_backupio.cpp
  test_bitcoinaddress.cpp
  test_blockclockdial.cpp
  test_blockclockhistory.cpp
  test_blockclockmodel.cpp
  test_bitcoinuri.cpp
  test_qmlfiledialog.cpp
  test_paymenturicontroller.cpp
  test_peerselectioncontroller.cpp
  test_postonboardingwalletroutecontroller.cpp
  test_walletnavigationcontroller.cpp
  test_receiveaddressmodel.cpp
  test_paymenturihandler.cpp
  test_paymenturiserver.cpp
  test_amountparse.cpp
  test_bitcoinamount.cpp
  test_debuglogmodel.cpp
  test_desktoptrayiconcontroller.cpp
  test_desktopwindowbehaviormodel.cpp
  test_peerlistmodel.cpp
  test_peerstatsutil.cpp
  test_psbtqmlmodel.cpp
  test_listdiff.cpp
  test_strand.cpp
  test_threadpool.cpp
  test_walletqmlmodel.cpp
  test_walletqmlmodeltransaction.cpp
  test_qmlbitcoinunits.cpp
  test_imageprovider.cpp
  test_qmlengine.cpp
  test_nodemodel.cpp
  test_networkstyle.cpp
  test_networkstatusmodel.cpp
  test_networktraffictower.cpp
  test_qmlinitexecutor_api.cpp
  test_shutdownproducers.cpp
  test_fonts.cpp
  test_guiargs.cpp
  test_options_model.cpp
  test_externalsignermodel.cpp
  test_async_options.cpp
  test_onboarding_storage.cpp
  test_onboardingasync.cpp
  test_banlistmodel.cpp
  test_walletlistmodel.cpp
  test_bumptransactionmodel.cpp
  test_walletmanager.cpp
  test_viewonlyimport.cpp
  test_descriptorhighlighter.cpp
  test_walletbackupmodel.cpp
  test_walletdescriptorsmodel.cpp
  test_walletsecuritymodel.cpp
  test_walletsession.cpp
  test_display_settings.cpp
  test_addresslistmodel.cpp
  test_receiverequesthistorymodel.cpp
  test_transaction.cpp
  test_transactionactivity.cpp
  test_transactionactivitymodel.cpp
  test_activityfilterproxymodel.cpp
  test_applocale.cpp
  test_qmlcachepolicy.cpp
  test_qtinfolog.cpp
  test_qtmessagefilter.cpp
  test_rpccommandexecutor.cpp
  test_rpcconsolemodel.cpp
  test_sendrecipientslistmodel.cpp
  test_signverifymessagemodel.cpp
  test_syncprogresstracker.cpp
  test_urlopener.cpp
  test_coinslistmodel.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../bitcoin/src/util/chaintype.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/models/bitcoinuri.cpp
)

target_compile_definitions(bitcoinqml_unit_tests
  PRIVATE
    BITCOINQML_NO_TEST_MAIN
)

target_include_directories(bitcoinqml_unit_tests
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../bitcoin/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../bitcoin/src/univalue/include
    ${CMAKE_CURRENT_BINARY_DIR}/../bitcoin/src
)

target_link_libraries(bitcoinqml_unit_tests
  PRIVATE
    bitcoinqml
    bitcoin_wallet
    bitcoin_common
    bitcoin_util
    bitcoin_node
    Qt6::Core
    Qt6::Gui
    Qt6::Quick
    Qt6::Network
    Qt6::Test
    Qt6::Widgets
    $<$<PLATFORM_ID:Darwin>:-framework\ CoreFoundation>
)

add_test(NAME bitcoinqml_unit_tests COMMAND bitcoinqml_unit_tests -platform minimal)
set_tests_properties(bitcoinqml_unit_tests PROPERTIES TIMEOUT 300)

if(ENABLE_TEST_AUTOMATION AND UNIX)
  add_test(NAME bitcoinqml_configured_datadir_tests
    COMMAND ${CMAKE_COMMAND} -E env BITCOIN_CORE_APP=$<TARGET_FILE:bitcoin-core-app>
      ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/functional/qml_test_configured_datadir.py
  )
  set_tests_properties(bitcoinqml_configured_datadir_tests PROPERTIES
    TIMEOUT 180
    ENVIRONMENT "QML_TEST_QT_VERSION=${Qt6_VERSION}"
  )
endif()

qt6_add_resources(QMLTESTS_QRC_CPP ${QML_QRC} qml/bitcoin_qmltests.qrc)

add_executable(bitcoinqml_qmltests
  qml/qml_tests_main.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/amountparse.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/applocale.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/bitcoinamount.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/bitcoinunits.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/buttonkeyactivation.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/components/blockclockdial.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/controls/linegraph.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/datelocale.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/descriptorhighlighter.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/filepaths.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/models/globalpreferences.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/models/preferencesstore.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/models/transactionactivitydetails.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/strand.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/localeformat.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/localeinteger.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/motionpreference.h
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/controllers/paymenturicontroller.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/controllers/peerselectioncontroller.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/controllers/postonboardingwalletroutecontroller.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/controllers/walletnavigationcontroller.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/paymenturihandler.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/qmlcachepolicy.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/qrimageprovider.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../qml/urlopener.h
  ${QMLTESTS_QRC_CPP}
)

# Also scan test resources so static builds retain their QtTest QML plugin.
bitcoin_qml_add_application_sources(bitcoinqml_qmltests SCAN_IMPORTS)

target_compile_definitions(bitcoinqml_qmltests
  PRIVATE
    BITCOINQML_QML_SOURCE_DIR="qrc:/qml"
    QUICK_TEST_SOURCE_DIR=":/test/qml"
    BITCOINQML_QML_TEST_MOCKS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/mocks/qml"
)

target_link_libraries(bitcoinqml_qmltests
  PRIVATE
    sanitize_interface
    Qt6::Core
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickTest
    Qt6::Test
    Qt6::Svg
    QRencode::QRencode
)

target_include_directories(bitcoinqml_qmltests
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../bitcoin/src
    ${PROJECT_BINARY_DIR}/bitcoin/src
)

set(qml_test_platform minimal)
# Run each embedded suite in a fresh process. Keep the no-argument binary
# available for reproducing failures across multiple engines.
set(qml_manifest "${CMAKE_CURRENT_SOURCE_DIR}/qml/bitcoin_qmltests.qrc")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${qml_manifest}")
file(STRINGS "${qml_manifest}" qml_entries REGEX "<file>tst_[^<]+[.]qml</file>")
set(qml_tests)
foreach(entry IN LISTS qml_entries)
  string(REGEX MATCH "tst_([^<]+)[.]qml" resource "${entry}")
  set(suite "bitcoinqml_qmltests_${CMAKE_MATCH_1}")
  add_test(NAME ${suite} COMMAND bitcoinqml_qmltests
    -platform ${qml_test_platform} -input ":/test/qml/${resource}")
  list(APPEND qml_tests ${suite})
endforeach()
if(NOT qml_tests)
  message(FATAL_ERROR "No QML test suites found in ${qml_manifest}")
endif()
set_tests_properties(${qml_tests} PROPERTIES LABELS qml TIMEOUT 120)
# Keep the longer timeout until we have CI timings for the shared showcase.
set_tests_properties(bitcoinqml_qmltests_designsystem PROPERTIES TIMEOUT 300)

# Keep warning enforcement disabled on Qt 6.2 to match qml_tests_main.cpp.
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.3)
  # Fail on any unexpected Qt/QML warning or critical message across startup,
  # initTestCase, test functions, cleanupTestCase, and teardown. Qt Test
  # suppresses QWARN for messages matched by ignoreWarning(). Never silence
  # qml, js, or default categories via QT_LOGGING_RULES.
  set_tests_properties(${qml_tests} PROPERTIES
    FAIL_REGULAR_EXPRESSION "(QWARN[ ]*:|QCRITICAL[ ]*:|\\[(warning|critical)\\] )")
endif()

add_test(NAME bitcoinqml_qmlwarning_tests
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/qml/test_warnings.py
    $<TARGET_FILE:bitcoinqml_qmltests> ${Qt6_VERSION} ${qml_test_platform} ${PROJECT_BINARY_DIR} ${CMAKE_CTEST_COMMAND}
)
set_tests_properties(bitcoinqml_qmlwarning_tests PROPERTIES TIMEOUT 120 LABELS qml
  ENVIRONMENT "QT_QUICK_BACKEND=software")

set(gui_test_environment "QT_QPA_PLATFORM=minimal;QT_QUICK_BACKEND=software")
set_tests_properties(bitcoinqml_unit_tests bitcoinqml_bootstrap_tests bitcoinqml_test_directory_checks
  bitcoinqml_process_checks bitcoinqml_cache_policy_checks qml_scenario_runner PROPERTIES LABELS unit)
set_tests_properties(bitcoinqml_unit_tests bitcoinqml_bootstrap_tests ${qml_tests} PROPERTIES
  ENVIRONMENT "${gui_test_environment}")
# Include severity and category so CTest's warning check distinguishes
# console.warn()/qWarning() from console.log()/qDebug() outside QTest.
set_property(TEST ${qml_tests} APPEND PROPERTY ENVIRONMENT
  "QT_MESSAGE_PATTERN=[%{type}] %{category}: %{message}")
if(Qt6_VERSION VERSION_GREATER_EQUAL 6.8)
  # Work around an intermittent QV4 incremental-GC crash observed during
  # multi-window QML test churn on Qt 6.8-6.10 (e.g. Ubuntu 26.04 Qt 6.10.2).
  # QV4_GC_TIMELIMIT=0 restores non-incremental GC without disabling garbage
  # collection.
  set_property(TEST ${qml_tests} bitcoinqml_qmlwarning_tests APPEND PROPERTY ENVIRONMENT
    "QV4_GC_TIMELIMIT=0")
endif()

get_target_property(qt_lib_type Qt6::Core TYPE)
if(qt_lib_type STREQUAL "STATIC_LIBRARY")
  qt6_import_plugins(bitcoinqml_bootstrap_tests INCLUDE Qt6::QMinimalIntegrationPlugin)
  qt6_import_plugins(bitcoinqml_unit_tests INCLUDE Qt6::QMinimalIntegrationPlugin)
  qt6_import_qml_plugins(bitcoinqml_unit_tests)
  qt6_import_plugins(bitcoinqml_qmltests INCLUDE Qt6::QMinimalIntegrationPlugin Qt6::QSvgPlugin Qt6::QSvgIconPlugin)
  qt6_import_qml_plugins(bitcoinqml_qmltests)
  target_link_libraries(bitcoinqml_qmltests PRIVATE
    Qt6::LabsPlatformplugin
    Qt6::qtquickdialogsplugin
  )
  if(Qt6_VERSION VERSION_GREATER_EQUAL 6.5)
    target_link_libraries(bitcoinqml_qmltests PRIVATE Qt6::qtqmlcoreplugin)
  else()
    target_link_libraries(bitcoinqml_qmltests PRIVATE Qt6::qmlsettingsplugin)
  endif()
endif()

add_subdirectory(integration)

if(ENABLE_TEST_AUTOMATION AND UNIX)
  add_executable(bitcoinqml_startup_error_tests test_startup_errors.cpp)
  target_link_libraries(bitcoinqml_startup_error_tests PRIVATE bitcoinqml bitcoinqt Qt6::Test)
  target_include_directories(bitcoinqml_startup_error_tests PRIVATE ${PROJECT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/bitcoin/src ${PROJECT_BINARY_DIR}/bitcoin/src)
  bitcoin_qml_add_application_sources(bitcoinqml_startup_error_tests)
  add_test(NAME bitcoinqml_startup_error_tests
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/functional/qml_test_startup_errors.py $<TARGET_FILE:bitcoinqml_startup_error_tests>)
  set_tests_properties(bitcoinqml_startup_error_tests PROPERTIES TIMEOUT 150)
  if(qt_lib_type STREQUAL "STATIC_LIBRARY")
    qt6_import_plugins(bitcoinqml_startup_error_tests INCLUDE Qt6::QMinimalIntegrationPlugin Qt6::QSvgPlugin Qt6::QSvgIconPlugin)
    target_link_libraries(bitcoinqml_startup_error_tests PRIVATE Qt6::LabsPlatformplugin Qt6::qtquickdialogsplugin)
    if(Qt6_VERSION VERSION_GREATER_EQUAL 6.5)
      target_link_libraries(bitcoinqml_startup_error_tests PRIVATE Qt6::qtqmlcoreplugin)
    else()
      target_link_libraries(bitcoinqml_startup_error_tests PRIVATE Qt6::qmlsettingsplugin)
    endif()
  endif()
endif()
