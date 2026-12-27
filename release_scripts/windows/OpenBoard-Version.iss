#ifndef ProductRoot
#define ProductRoot "..\..\build\win32\release\product"
#endif
; The client has fixed VERSIONINFO but no VarFileInfo language translation
; table, so a default-language string lookup can return an empty version.
; Read the mandatory numeric resource instead and refuse unversioned builds.
#define ApplicationVersionMajor 0
#define ApplicationVersionMinor 0
#define ApplicationVersionPatch 0
#define ApplicationVersionBuild 0
#if GetVersionComponents(ProductRoot + "\OpenBoard.exe", ApplicationVersionMajor, ApplicationVersionMinor, ApplicationVersionPatch, ApplicationVersionBuild) == ""
  #error Unable to read the OpenBoard executable version
#endif
#define ApplicationVersion Str(ApplicationVersionMajor) + "." + Str(ApplicationVersionMinor) + "." + Str(ApplicationVersionPatch)
; The public build supplies the expected version from version.txt.
#ifdef ExpectedVersion
  #if ApplicationVersion != ExpectedVersion
    #error OpenBoard.exe does not match the requested release version
  #endif
  #if ApplicationVersionBuild != 240
    #error The public package requires a stable OpenBoard executable
  #endif
#endif
