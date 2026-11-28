@rem Gradle wrapper batch script for Windows
@if "%DEBUG%"=="" @echo off
@rem Set local scope for the variables with windows NT shell
setlocal
set APP_HOME=%~dp0
set GRADLE_OPTS=%GRADLE_OPTS% "-Dorg.gradle.daemon=true"
%JAVA_HOME%\bin\java.exe -jar "%APP_HOME%\gradle\wrapper\gradle-wrapper.jar" %*
endlocal
