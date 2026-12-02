# 三端整合使用 MSVC 2022 和 CMake，所有成员目标一起构建和测试。
param(
    [ValidateSet('Debug','Release')][string]$Configuration = 'Debug',
    [string]$SodiumRoot = $env:SODIUM_ROOT,
    [switch]$WithoutSession
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$build = Join-Path $root $(if ($WithoutSession) {'build/default'} else {'build/integration'})
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $installation = & $vswhere -latest -products '*' -property installationPath
    $cmake = Join-Path $installation 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
}
$ctest = Join-Path (Split-Path $cmake) 'ctest.exe'
$options = @('-DCOURSE_REGISTRATION_WITH_SESSION=OFF','-DCOURSE_REGISTRATION_USE_SODIUM=OFF')
if (-not $WithoutSession) {
    if (-not $SodiumRoot) { throw '请通过 -SodiumRoot 指定官方 libsodium 动态包目录。' }
    $options = @('-DCOURSE_REGISTRATION_WITH_SESSION=ON','-DCOURSE_REGISTRATION_USE_SODIUM=ON',"-DSODIUM_ROOT=$SodiumRoot")
}
& $cmake -S $root -B $build -G 'Visual Studio 17 2022' -A x64 @options
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& $cmake --build $build --config $Configuration --parallel 3
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
# 两套旧 assert 测试在 Release 明确跳过，其余检查实际执行。
& $ctest --test-dir $build -C $Configuration --output-on-failure
exit $LASTEXITCODE