function(test)
   test_base(${ARGV})
   set_target_properties(${ARGV0} PROPERTIES FOLDER repro/Tests)
   target_link_libraries(${ARGV0} repro)
   set_tests_properties(${ARGV0} PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
endfunction()

#test(testDispatcher testDispatcher.cxx)

# A test linked against reprolib, with the DLLs it needs copied next to it on
# Windows
function(reprolib_test)
   test_base(${ARGV})
   set_target_properties(${ARGV0} PROPERTIES FOLDER repro/Tests)
   target_link_libraries(${ARGV0} reprolib)
   if(WIN32)
      if(WITH_SSL AND TARGET OPENSSL)
         add_custom_command ( TARGET ${ARGV0} POST_BUILD
           COMMAND ${CMAKE_COMMAND} -E copy_if_different
           $<TARGET_FILE:OPENSSL> $<TARGET_FILE_DIR:${ARGV0}>
           COMMAND_EXPAND_LISTS
         )
      endif()
      if(USE_BDB)
         add_custom_command ( TARGET ${ARGV0} POST_BUILD
           COMMAND ${CMAKE_COMMAND} -E copy_if_different
           $<TARGET_FILE:BERKELEYDB> $<TARGET_FILE_DIR:${ARGV0}>
           COMMAND_EXPAND_LISTS
         )
      endif()
   endif()
endfunction()

# Runs the server checks only for the backends given a server through the
# REPRO_TEST_MYSQL_* / REPRO_TEST_PGSQL_* environment variables (see the
# comment at the top of testSqlDb.cxx)
reprolib_test(testSqlDb testSqlDb.cxx)

reprolib_test(testWsConnectionValidator testWsConnectionValidator.cxx)

reprolib_test(testBindingToken testBindingToken.cxx)

# The HTTP server is part of the repro executable, not of reprolib
reprolib_test(testHttpConnection testHttpConnection.cxx ../HttpBase.cxx ../HttpConnection.cxx ../ReproVersion.cxx)

reprolib_test(testOutboundFlowTable testOutboundFlowTable.cxx)

reprolib_test(testLoadBalancerTargetHandler testLoadBalancerTargetHandler.cxx)
