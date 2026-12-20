find_package(Qt6 REQUIRED COMPONENTS Test PrintSupport)

# In-process mock of Google's OAuth + Gmail endpoints (tests and screenshots
# only; never linked into the app).
add_library(zmail_mock STATIC mock/MockGoogle.cpp mock/MockGoogle.h mock/FakeImapServer.cpp mock/FakeImapServer.h mock/FakeSmtpServer.h)
target_include_directories(zmail_mock PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zmail_mock PUBLIC zmail_app)

function(zmail_add_test name)
  add_executable(${name} ${name}.cpp DemoData.cpp)
  target_link_libraries(${name} PRIVATE zmail_app zmail_mock Qt6::Test)
  add_test(NAME ${name} COMMAND ${name})
  # Headless: no display needed in CI. Never touch the real keyring/config.
  set_tests_properties(${name} PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;ZMAIL_OAUTH_CLIENT=${CMAKE_CURRENT_BINARY_DIR}/no-such-client.json;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/xdg-config;ZMAIL_MARK_READ_DELAY_MS=0;ZMAIL_SEND_DELAY_MS=0")
endfunction()

zmail_add_test(tst_version)
zmail_add_test(tst_minisign) # minisign signatures on SHA256SUMS (real minisign output + generated keys)
target_compile_definitions(tst_minisign PRIVATE ZMAIL_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
zmail_add_test(tst_update) # self-update: release JSON, checksums, signatures, the whole flow against a local fake GitHub
target_compile_definitions(tst_update PRIVATE ZMAIL_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
set_tests_properties(tst_update PROPERTIES TIMEOUT 240)
zmail_add_test(tst_lowsec)
add_test(NAME check_action_pins COMMAND sh "${CMAKE_SOURCE_DIR}/tools/check-action-pins.sh")
zmail_add_test(tst_listfixes)
zmail_add_test(tst_mainwindow)
zmail_add_test(tst_limits)
zmail_add_test(tst_compose)
zmail_add_test(tst_search)
zmail_add_test(tst_localfiles)
zmail_add_test(tst_signatures)
zmail_add_test(tst_listactions)
zmail_add_test(tst_viewdelete) # Delete outside the Inbox (0.4.2)
zmail_add_test(tst_theme)
zmail_add_test(tst_themefile) # data shared with zterminal
target_compile_definitions(tst_themefile PRIVATE ZMAIL_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
zmail_add_test(tst_auth)
zmail_add_test(tst_sync)
zmail_add_test(tst_labels) # Labels as folders
zmail_add_test(tst_connect)
zmail_add_test(tst_apppassword) # Gmail (app password): keyring, Test button, account dialog
zmail_add_test(tst_imap) # Gmail (app password): IMAP read path, IDLE, CONDSTORE (fake server)
zmail_add_test(tst_imapactions) # Gmail (app password): changing mail, folders, X-GM-RAW search, attachments
zmail_add_test(tst_smtp) # Gmail (app password): SMTP send, Send Queued, drafts in [Gmail]/Drafts
zmail_add_test(tst_imapextras) # Gmail (app password): snooze, Gmail limits + backoff, display name, no vacation
zmail_add_test(tst_imapfolders) # Gmail (app password): nested folders, drag-and-drop, rename/delete in the window
zmail_add_test(tst_imapspam) # Gmail (app password): Spam always listed, Junk / Not Junk
zmail_add_test(tst_emptyjunk) # Empty Junk: Spam to Trash in batches, count, throttle, Stop (IMAP + Gmail API + window)
zmail_add_test(tst_contacts)
zmail_add_test(tst_headercontacts) # right-click a person in the message header: add / edit contact
zmail_add_test(tst_send)
zmail_add_test(tst_viewer)
zmail_add_test(tst_idle)
zmail_add_test(tst_remoteimages)
zmail_add_test(tst_sound)
zmail_add_test(tst_junk)
zmail_add_test(tst_snooze)
zmail_add_test(tst_rulecommand) # a filter's "run a program" action: off by default, no shell, environment only, cap and timeout
zmail_add_test(tst_activityenvelope) # the status bar's envelope: in while fetching, out while sending; View switch
zmail_add_test(tst_quiethours) # quiet hours: the window (incl. across midnight) and its settings
zmail_add_test(tst_rules) # filters: matching, storage, the editor, what they do to mail
zmail_add_test(tst_extras) # unsubscribe, read delay, vacation responder, invitations, sent sound
zmail_add_test(tst_sanitizer) # corpus + seeded random property tests
zmail_add_test(tst_offthread) # 1.1.0: large-message parse/sanitize/HtmlFit off the UI thread, stale-result guard
# The same suites with every message counted as large, so the sync engines'
# off-thread parse paths run end to end.
foreach(t tst_imap tst_sync)
  add_test(NAME ${t}_offthread COMMAND ${t})
  set_tests_properties(${t}_offthread PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;ZMAIL_OAUTH_CLIENT=${CMAKE_CURRENT_BINARY_DIR}/no-such-client.json;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/xdg-config-offthread;ZMAIL_MARK_READ_DELAY_MS=0;ZMAIL_SEND_DELAY_MS=0;ZMAIL_OFFTHREAD_BYTES=0")
endforeach()
zmail_add_test(tst_authresults) # 1.0.4: SPF/DKIM/DMARC + display-name banner (synthetic headers)
zmail_add_test(tst_accessibility) # 1.1.2: accessible names on the main widgets
foreach(t tst_viewer tst_idle)
  target_compile_definitions(${t} PRIVATE ZMAIL_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
endforeach()

# Offline screenshot driver: zmail against the mock server.
add_executable(zmail_mockshot mockshot.cpp DemoData.cpp)
target_link_libraries(zmail_mockshot PRIVATE zmail_app zmail_mock)

# Offscreen screenshots of the app-password account dialog (fake servers, fake password).
add_executable(zmail_dialogshot dialogshot.cpp DemoData.cpp mock/FakeMailServer.h)
target_link_libraries(zmail_dialogshot PRIVATE zmail_app zmail_mock Qt6::Test)

# Offscreen screenshots of the self-update flow (fake GitHub, made-up release).
add_executable(zmail_updateshot updateshot.cpp DemoData.cpp)
target_link_libraries(zmail_updateshot PRIVATE zmail_app zmail_mock Qt6::Test)

# Built WITHOUT DemoData.cpp: the real app's default (no sample mail).
add_executable(tst_nodemo tst_nodemo.cpp)
target_link_libraries(tst_nodemo PRIVATE zmail_app zmail_mock Qt6::Test)
add_test(NAME tst_nodemo COMMAND tst_nodemo)
set_tests_properties(tst_nodemo PROPERTIES ENVIRONMENT
  "QT_QPA_PLATFORM=offscreen;ZMAIL_OAUTH_CLIENT=${CMAKE_CURRENT_BINARY_DIR}/no-such-client.json;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/xdg-config;ZMAIL_MARK_READ_DELAY_MS=0;ZMAIL_SEND_DELAY_MS=0")
