# Headers that belong to the repro executable.  CommandServer uses ReproRunner
# and WebAdmin, which only exist here, so it lives here too rather than in
# reprolib.
set(REPRO_INCLUDES
   CommandServer.hxx
   CommandServerThread.hxx
   HttpBase.hxx
   HttpConnection.hxx
   ReproRunner.hxx
   ReproVersion.hxx
   RestAdmin.hxx
   WebAdmin.hxx
   WebAdminThread.hxx
)

add_executable(repro
   repro.cxx
   CommandServer.cxx
   CommandServerThread.cxx
   HttpBase.cxx
   HttpConnection.cxx
   ReproRunner.cxx
   ReproVersion.cxx
   RestAdmin.cxx
   WebAdmin.cxx
   WebAdminThread.cxx
   ${REPRO_INCLUDES}
)

set_target_properties(repro PROPERTIES FOLDER repro)
target_link_libraries(repro PUBLIC reprolib)

# dh2048.pem holds the standard MODP Group 14 parameters from RFC 3526 and lets
# repro be run in place with the TlsDHParamsFilename default in repro.config.
# The Linux packages do NOT ship it - they generate a file at install time (see
# debian/repro.postinst and the %post scriptlet in resiprocate.spec.in).
set(CONFIG_FILES
   ${CMAKE_SOURCE_DIR}/repro/users.txt
   ${CMAKE_SOURCE_DIR}/repro/repro.config
   ${CMAKE_SOURCE_DIR}/repro/dh2048.pem
)

target_sources(repro PRIVATE ${CONFIG_FILES})

add_custom_command ( TARGET repro POST_BUILD
   COMMAND ${CMAKE_COMMAND} -E copy_if_different
   ${CONFIG_FILES} ${CMAKE_BINARY_DIR}/repro
   COMMAND_EXPAND_LISTS
)

install(TARGETS repro DESTINATION ${CMAKE_INSTALL_SBINDIR})
if(WIN32)
  if(WITH_SSL AND TARGET OPENSSL)
     add_custom_command ( TARGET repro POST_BUILD
       COMMAND ${CMAKE_COMMAND} -E copy_if_different
       $<TARGET_FILE:OPENSSL> $<TARGET_FILE_DIR:repro>
       COMMAND_EXPAND_LISTS
     )
  endif()
  if(USE_BDB)
     add_custom_command ( TARGET repro POST_BUILD
       COMMAND ${CMAKE_COMMAND} -E copy_if_different
       $<TARGET_FILE:BERKELEYDB> $<TARGET_FILE_DIR:repro>
       COMMAND_EXPAND_LISTS
     )
  endif()
  # For windows only - move config and users.txt to install location, so repro can be run in place
  install(FILES users.txt repro.config dh2048.pem DESTINATION ${CMAKE_INSTALL_SBINDIR})
else()
  install(FILES doc/repro.8 doc/reprocmd.8 DESTINATION ${CMAKE_INSTALL_MANDIR}/man8)
endif()

set(INCLUDES
   AbstractDb.hxx
   AccountingCollector.hxx
   Ack200DoneMessage.hxx
   AclStore.hxx
   AsyncProcessor.hxx
   AsyncProcessorMessage.hxx
   AsyncProcessorWorker.hxx
   AuthenticatorFactory.hxx
   BerkeleyDb.hxx
   BasicWsConnectionValidator.hxx
   ConfigStore.hxx
   FilterStore.hxx
   ForkControlMessage.hxx
   monkeys/AmIResponsible.hxx
   monkeys/CertificateAuthenticator.hxx
   monkeys/CookieAuthenticator.hxx
   monkeys/ConstantLocationMonkey.hxx
   monkeys/DigestAuthenticator.hxx
   monkeys/GruuMonkey.hxx
   monkeys/IsTrustedNode.hxx
   monkeys/LocationServer.hxx
   monkeys/OutboundTargetHandler.hxx
   monkeys/QValueTargetHandler.hxx
   monkeys/RADIUSAuthenticator.hxx
   monkeys/RecursiveRedirect.hxx
   monkeys/SimpleStaticRoute.hxx
   monkeys/SimpleTargetHandler.hxx
   monkeys/StaticRoute.hxx
   monkeys/StrictRouteFixup.hxx
   monkeys/GeoProximityTargetSorter.hxx
   monkeys/LoadBalancerTargetHandler.hxx
   monkeys/RequestFilter.hxx
   monkeys/MessageSilo.hxx
   MySqlDb.hxx
   OutboundFlowTable.hxx
   OutboundTarget.hxx
   PersistentMessageQueue.hxx
   Plugin.hxx
   PostgreSqlDb.hxx
   ProcessorChain.hxx
   Processor.hxx
   ProcessorMessage.hxx
   Proxy.hxx
   ProxyConfig.hxx
   QValueTarget.hxx
   Registrar.hxx
   RegSyncClient.hxx
   RegSyncServer.hxx
   RegSyncServerThread.hxx
   ReproAuthenticatorFactory.hxx
   ReproRADIUSServerAuthManager.hxx
   ReproServerAuthManager.hxx
   ReproTlsPeerAuthManager.hxx
   RequestContext.hxx
   ResponseContext.hxx
   RouteStore.hxx
   RRDecorator.hxx
   SiloStore.hxx
   SqlDb.hxx
   stateAgents/CertPublicationHandler.hxx
   stateAgents/CertServer.hxx
   stateAgents/CertSubscriptionHandler.hxx
   stateAgents/PresencePublicationHandler.hxx
   stateAgents/PresenceServer.hxx
   stateAgents/PresenceSubscriptionHandler.hxx
   stateAgents/PrivateKeyPublicationHandler.hxx
   stateAgents/PrivateKeySubscriptionHandler.hxx
   StaticRegStore.hxx
   Store.hxx
   Target.hxx
   TimerCMessage.hxx
   TlsPeerIdentityInfo.hxx
   TlsPeerIdentityStore.hxx
   UserAuthGrabber.hxx
   UserInfoMessage.hxx
   UserStore.hxx
   XmlRpcConnection.hxx
   XmlRpcServerBase.hxx
)

add_library(reprolib
   BerkeleyDb.cxx
   RouteStore.cxx
   UserStore.cxx
   ConfigStore.cxx
   AclStore.cxx
   StaticRegStore.cxx
   FilterStore.cxx
   SiloStore.cxx
   Store.cxx
   AbstractDb.cxx
   BasicWsConnectionValidator.cxx

   ProxyConfig.cxx

   AccountingCollector.cxx
   Proxy.cxx
   Registrar.cxx
   RegSyncClient.cxx
   RegSyncServer.cxx
   RegSyncServerThread.cxx
   ReproAuthenticatorFactory.cxx
   ReproRADIUSServerAuthManager.cxx
   ReproServerAuthManager.cxx
   ReproTlsPeerAuthManager.cxx
   RequestContext.cxx
   ResponseContext.cxx
   RRDecorator.cxx
   SqlDb.cxx
   Processor.cxx
   ProcessorChain.cxx
   Target.cxx
   TlsPeerIdentityStore.cxx
   UserAuthGrabber.cxx
   XmlRpcConnection.cxx
   XmlRpcServerBase.cxx
   OutboundFlowTable.cxx
   OutboundTarget.cxx
   PersistentMessageQueue.cxx
   QValueTarget.cxx

   stateAgents/PresenceServer.cxx
   stateAgents/PresencePublicationHandler.cxx
   stateAgents/PresenceSubscriptionHandler.cxx
   monkeys/CertificateAuthenticator.cxx
   monkeys/DigestAuthenticator.cxx
   monkeys/CookieAuthenticator.cxx
   monkeys/StrictRouteFixup.cxx
   monkeys/AmIResponsible.cxx
   monkeys/IsTrustedNode.cxx
   monkeys/ConstantLocationMonkey.cxx
   monkeys/LocationServer.cxx
   monkeys/OutboundTargetHandler.cxx
   monkeys/RADIUSAuthenticator.cxx
   monkeys/RecursiveRedirect.cxx
   monkeys/SimpleStaticRoute.cxx
   monkeys/StaticRoute.cxx
   monkeys/QValueTargetHandler.cxx
   monkeys/SimpleTargetHandler.cxx
   monkeys/GeoProximityTargetSorter.cxx
   monkeys/LoadBalancerTargetHandler.cxx
   monkeys/RequestFilter.cxx
   monkeys/MessageSilo.cxx

   ${INCLUDES}
)

target_add_conditional_sources(reprolib OPENSSL_FOUND
   stateAgents/CertServer.cxx
   stateAgents/CertPublicationHandler.cxx
   stateAgents/CertSubscriptionHandler.cxx
   stateAgents/PrivateKeyPublicationHandler.cxx
   stateAgents/PrivateKeySubscriptionHandler.cxx
)

target_add_conditional_sources(reprolib BUILD_DSO_PLUGINS
   Plugin.cxx
)

target_link_libraries(reprolib PUBLIC dum)
if(BUILD_DSO_PLUGINS)
   target_link_libraries(reprolib PUBLIC ${CMAKE_DL_LIBS})
endif()

target_include_directories(reprolib PUBLIC ${BERKELEYDB_INCLUDE_DIRS})
if(USE_NUGET)
  target_link_libraries(reprolib PUBLIC BERKELEYDB)
else()
  target_link_libraries(reprolib PUBLIC ${BERKELEYDB_LIBRARIES})
endif()

target_include_directories(reprolib PUBLIC ${PROJECT_SOURCE_DIR})
target_include_directories(reprolib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(reprolib PUBLIC ${CMAKE_CURRENT_BINARY_DIR})

target_include_directories(reprolib PUBLIC ${CAJUN_INCLUDE_DIRS})
target_include_directories(reprolib PUBLIC ${PCRE_INCLUDE_DIRS})
target_link_libraries(reprolib PUBLIC ${PCRE_LIBRARIES})
if(USE_MAXMIND_GEOIP)
   target_include_directories(reprolib PUBLIC ${GEOIP_INCLUDE_DIRS})
   target_link_libraries(reprolib PUBLIC ${GEOIP_LIBRARIES})
endif()

target_add_conditional_sources(reprolib MySQL_FOUND
   MySqlDb.cxx
   )
target_link_libraries(reprolib PUBLIC ${MySQL_LIBRARIES})
target_include_directories(reprolib PUBLIC ${MySQL_INCLUDE_DIRS})

target_add_conditional_sources(reprolib USE_POSTGRESQL
   PostgreSqlDb.cxx
   )

if(USE_POSTGRESQL)
   # for some reason we can't use PostgreSQL_LIBRARIES here...
   target_link_libraries(reprolib PUBLIC PostgreSQL::PostgreSQL)
endif()

version_libname(reprolib)

target_include_directories(repro PUBLIC ${PostgreSQL_INCLUDE_DIR})

set_target_properties(reprolib PROPERTIES FOLDER repro)

install(TARGETS reprolib DESTINATION ${CMAKE_INSTALL_LIBDIR})

install_and_preserve_hierarchy(${CMAKE_INSTALL_INCLUDEDIR}/repro ${INCLUDES})

if(BUILD_DSO_PLUGINS)
   add_subdirectory(plugins)
endif()

add_subdirectory(accountingconsumers)
add_subdirectory(reprocmd)
if(BUILD_TESTING)
    add_subdirectory(test)
endif()
