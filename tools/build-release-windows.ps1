# SPDX-License-Identifier: GPL-3.0-only
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $QtRoot,
    [Parameter(Mandatory)][string] $QtLicenses,
    [string] $Workspace
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if ([string]::IsNullOrWhiteSpace($Workspace)) {
    $Workspace = Join-Path $repo 'build'
}
$build = Join-Path $Workspace 'mmp-build'
$stage = Join-Path $Workspace 'mmp-windows'
$run = Join-Path $Workspace 'mmp-run'
$fixture = Join-Path $Workspace 'mmp-fixture'

$vcpkg = Split-Path (Get-Command vcpkg).Source
# Native H.264 visits link the static vcpkg FFmpeg (avcodec/avutil + x264).
cmake -S $repo -B $build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$vcpkg/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static-md -DCMAKE_BUILD_TYPE=Release -DMMP_BUILD_QT=ON -DMMP_VISIT_VIDEO=ON "-DCMAKE_PREFIX_PATH=$QtRoot"
if (!(Select-String -Path (Join-Path $build 'CMakeCache.txt') -Pattern '^MMP_FFMPEG_USABLE:INTERNAL=1$' -Quiet)) {
    $configureLog = Join-Path $build 'CMakeFiles/CMakeConfigureLog.yaml'
    if (Test-Path $configureLog) { Get-Content $configureLog -Tail 200 }
    throw 'Windows release requires native FFmpeg H.264 support'
}
cmake --build $build --config Release --parallel 4
cmake --install $build --prefix $stage --config Release

$exe = 'MikuMikuPerch.exe'
& (Join-Path $QtRoot 'bin/windeployqt.exe') --release --no-translations --no-opengl-sw --no-compiler-runtime (Join-Path $stage $exe)
# Ship the app-local MSVC redistributables built for this toolset.
$crt = Join-Path $env:VCToolsRedistDir 'x64/Microsoft.VC143.CRT'
Copy-Item (Join-Path $crt '*.dll') -Destination $stage
# The DX shader-compiler DLLs are loaded on demand only: the OpenGL renderer
# never requests a D3D12/DXIL shader. Dropping them keeps the package lean
# without a code path that could notice their absence.
foreach ($unused in 'dxcompiler.dll', 'dxil.dll', 'd3dcompiler_47.dll') {
    Remove-Item (Join-Path $stage $unused) -Force -ErrorAction SilentlyContinue
}
# The executable embeds its own Windows paths so the Linux ELF can live
# beside it and still discover the system xcb/Wayland integration.
if (Test-Path (Join-Path $stage 'qt.conf')) { throw 'A shared qt.conf breaks Linux plugin discovery.' }

$notices = New-Item -ItemType Directory -Force (Join-Path $stage 'licenses')
Copy-Item $QtLicenses -Recurse -Destination (Join-Path $notices.FullName 'Qt')
Copy-Item (Join-Path $repo 'LICENSE') -Destination (Join-Path $notices.FullName 'Mmp-LICENSE.txt')
Copy-Item (Join-Path $repo 'licenses/Original-Qt-dependencies.md') -Destination $notices.FullName
foreach ($dependency in 'openssl','ffmpeg','x264','zlib') {
    $copyright = Join-Path $vcpkg "installed/x64-windows-static-md/share/$dependency/copyright"
    if (!(Test-Path -LiteralPath $copyright -PathType Leaf)) {
        throw "Missing static dependency license notice: $dependency"
    }
    Copy-Item $copyright -Destination (Join-Path $notices.FullName "$dependency-copyright.txt")
}
@'
The Qt 6.8.3 runtime libraries and plugins in this package come from Qt Base and Qt Multimedia.
The corresponding source, notices and component license declarations are available at
https://github.com/qt/qtbase/tree/v6.8.3 and https://github.com/qt/qtmultimedia/tree/v6.8.3 .
License texts are in the Qt subdirectory.
'@ | Set-Content (Join-Path $notices.FullName 'Qt-runtime.txt') -Encoding utf8

foreach ($item in 'Qt6Core.dll','Qt6Gui.dll','Qt6Widgets.dll','Qt6Multimedia.dll','platforms/qwindows.dll',
                  'msvcp140.dll','vcruntime140.dll','licenses/Qt/LGPL-3.0-only.txt',
                  'mmp_plugin_sdk.dll','mmp_runtime3d.dll','include/mmp/sdk/Avatar.hpp',
                  'shaders/qt/MmdVS.glsl','shaders/qt/MmdPS.glsl','shaders/qt/ShadowVS.glsl',
                  'shaders/qt/ShadowPS.glsl','shaders/qt/BlurVS.glsl','shaders/qt/BlurPS.glsl') {
    if (!(Test-Path -LiteralPath (Join-Path $stage $item) -PathType Leaf)) { throw "Missing package file $item" }
}

$mesaDir = Join-Path $Workspace 'mmp-mesa'
$archive = Join-Path $Workspace 'mesa3d-26.3.1-release-msvc.7z'
Invoke-WebRequest 'https://github.com/pal1000/mesa-dist-win/releases/download/26.3.1/mesa3d-26.3.1-release-msvc.7z' -OutFile $archive
if ((Get-FileHash $archive -Algorithm SHA256).Hash -ne '64e84cf13d67dd354640bf443ed0445e6a83afd06a5729f0750b3744d633b3f1') {
    throw 'Unexpected Mesa archive digest'
}
7z x $archive "-o$mesaDir" '-y' 'x64/*'
$mesa = Join-Path $mesaDir 'x64'
function Install-TestDriver([string] $destination) {
    Copy-Item (Join-Path $mesa 'opengl32.dll') -Destination (Join-Path $destination 'opengl32sw.dll')
    Copy-Item (Join-Path $mesa 'libgallium_wgl.dll') -Destination $destination
    Copy-Item (Join-Path $mesa 'dxil.dll') -Destination $destination
}

$env:QT_QPA_PLATFORM = 'windows'
$env:QT_FORCE_STDERR_LOGGING = '1'
$env:QT_OPENGL = 'software'
$env:QT_OPENGL_DLL = 'opengl32sw'
$env:GALLIUM_DRIVER = 'llvmpipe'
$smoke = Get-ChildItem $build -Recurse -File -Filter 'original_render_test.exe' | Select-Object -First 1
if (!$smoke) { throw 'Missing PMX renderer test executable' }
Install-TestDriver $smoke.DirectoryName
$env:PATH = "$(Join-Path $QtRoot 'bin');$(Join-Path $build 'Release');$env:PATH"
ctest --test-dir $build -C Release -R '^original_' --no-tests=error --output-on-failure
ctest --test-dir $build -C Release -R '^visit_' --no-tests=error --output-on-failure
ctest --test-dir $build -C Release -R '^(mmp_runtime3d|mmp_)' --no-tests=error --output-on-failure

New-Item -ItemType Directory -Force $fixture | Out-Null
python (Join-Path $repo 'tests/tools/make_pmx_fixture.py') (Join-Path $fixture 'mascot.pmx')
# Run a separate copy of the release artifact. Only this copy receives the
# software driver needed by GitHub's GPU-less Windows worker.
Copy-Item $stage -Recurse -Destination $run
Install-TestDriver $run
$snapshot = Join-Path $run 'snapshot.png'
$start = [Diagnostics.ProcessStartInfo]::new((Join-Path $run $exe))
$start.UseShellExecute = $false
$start.WorkingDirectory = $Workspace
foreach ($arg in '--model',(Join-Path $fixture 'mascot.pmx'),'--snapshot',$snapshot,'--frames','30') {
    $start.ArgumentList.Add($arg)
}
$start.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
foreach ($name in 'QT_ROOT_DIR','QTDIR','QT_PLUGIN_PATH','QT_QPA_PLATFORM_PLUGIN_PATH',
                   'QML2_IMPORT_PATH','QML_IMPORT_PATH','CMAKE_PREFIX_PATH','VULKAN_SDK') {
    [void] $start.Environment.Remove($name)
}
$process = [Diagnostics.Process]::Start($start)
if (!$process.WaitForExit(90000)) {
    $process.Kill($true)
    throw 'Staged Qt application timed out while rendering its snapshot'
}
if ($process.ExitCode -ne 0) { throw "Staged Qt application exited with code $($process.ExitCode)" }

Add-Type -AssemblyName System.Drawing
$bitmap = [Drawing.Bitmap]::new($snapshot)
try {
    $background = 0
    $modelPixels = 0
    for ($y = 0; $y -lt $bitmap.Height; $y += 3) {
        for ($x = 0; $x -lt $bitmap.Width; $x += 3) {
            $p = $bitmap.GetPixel($x, $y)
            if ($p.A -eq 0) { $background++ }
            if ($p.A -ge 240 -and $p.G -gt $p.R + 20 -and $p.B -gt $p.G + 8) { $modelPixels++ }
        }
    }
    Write-Host "Snapshot sampled $background transparent background pixels and $modelPixels blue-green fixture pixels."
    if ($background -lt 50 -or $modelPixels -lt 50) { throw 'Missing transparent background or textured character' }
} finally {
    $bitmap.Dispose()
}
