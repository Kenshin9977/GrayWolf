# Dear ImGui with its Test Engine, for ui-test (src/GrayWolf/GrayWolf/UiTest.h), into x64\imgui-test.
#
# The engine changes imgui itself (its hooks are compiled into imgui.lib, imconfig.h turns them on), so it is
# never added to the vcpkg tree the Release build, CI and the other worktrees link: a vcpkg root of its own,
# taken by the Dev configuration alone when it is there. Without it Dev builds as before, with no ui-test.
#
# Its licence is its own (x64\imgui-test\...\share\imgui\copyright), free for a person or an open source
# program: in no Release. The same port as the shared tree's, so the same imgui version.
param([string]$Vcpkg = $env:VCPKG_ROOT, [switch]$Force)
$ErrorActionPreference = 'Stop'
if (-not $Vcpkg -or -not (Test-Path "$Vcpkg\vcpkg.exe")) { throw 'vcpkg not found: -Vcpkg <folder> or VCPKG_ROOT' }
$Root = Join-Path (Split-Path $PSScriptRoot -Parent) 'x64\imgui-test'
if ((Test-Path "$Root\x64-windows-static-md\include\imgui_te_engine.h") -and -not $Force) { "already there: $Root"; exit 0 }
$Work = Join-Path ([IO.Path]::GetTempPath()) "imgui-test-$PID"
& "$Vcpkg\vcpkg.exe" install 'imgui[docking-experimental,dx11-binding,win32-binding,test-engine]' --triplet x64-windows-static-md `
    "--x-install-root=$Root" "--x-buildtrees-root=$Work\buildtrees" "--x-packages-root=$Work\packages"
$Code = $LASTEXITCODE
if (Test-Path $Work) { Remove-Item -Recurse -Force $Work }
if ($Code -ne 0) { throw "vcpkg failed ($Code)" }
"installed: $Root (rebuild Dev)"
