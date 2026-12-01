# 编译并运行全部测试（Zhu Ziliang / Zhang Yikai）
# 用法：.\build_and_test.ps1 [-Configuration Debug|Release]
# 需要支持 C++17 的 g++（GCC 8.1+；持久化目标会自动追加 -lstdc++fs）。
# 公共会话和 HTTP 服务需要 libsodium。本机没有 MSVC，Debug 和 Release 都链接
# Release 版 libsodium.dll（Debug DLL 依赖 VCRUNTIME140D，MinGW 环境不可用）。
# 全部测试通过时脚本返回 0，任一测试失败返回 1。

param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Debug"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$gxx = if ($env:CXX) { $env:CXX } else { "g++" }
$build = Join-Path $root "build"
New-Item -ItemType Directory -Force -Path $build | Out-Null

$sodiumRoot = if ($env:SODIUM_ROOT) {
    $env:SODIUM_ROOT
} else {
    Join-Path $root "build\libsodium\libsodium"
}
$sodiumInclude = Join-Path $sodiumRoot "include"
$sodiumLib = Join-Path $sodiumRoot "x64\Release\v143\dynamic\libsodium.lib"
$sodiumDll = Join-Path $sodiumRoot "x64\Release\v143\dynamic\libsodium.dll"
if (-not (Test-Path -LiteralPath (Join-Path $sodiumInclude "sodium.h")) -or
    -not (Test-Path -LiteralPath $sodiumLib) -or
    -not (Test-Path -LiteralPath $sodiumDll)) {
    throw "缺少 libsodium：$sodiumRoot（需要 include\sodium.h 和 x64\Release\v143\dynamic\libsodium.lib/.dll）"
}
# 每个 exe 都要能在同目录找到 libsodium.dll。
Copy-Item -LiteralPath $sodiumDll -Destination $build -Force

# MinGW 的 COFF 目标格式对 section 数量有限制；session_tests 在 -g 下会触发
# “too many sections / file too big”。Debug 只保留 -O0，不生成调试符号。
$configFlags = if ($Configuration -eq "Release") { @("-O2", "-DNDEBUG") } else { @("-O0") }
$common = @("-std=c++17", "-Wall", "-Wextra", "-Iheader_files", "-Ithird_party",
            "-Ithird_party/httplib", "-Ithird_party/nlohmann") + $configFlags
$sodiumExtra = @("-DCOURSE_REGISTRATION_USE_SODIUM", "-I$sodiumInclude",
                 $sodiumLib, "-lws2_32", "-lstdc++fs")

# 公共会话依赖的源文件集合（认证、密码、持久化、角色服务）。
$sessionSources = @(
    "source_code/course_registration_business_rules.cpp",
    "source_code/teacher_and_administration_services.cpp",
    "source_code/student_query_and_timetable_services.cpp",
    "source_code/persistence_service.cpp",
    "source_code/persistent_registration_service.cpp",
    "source_code/persistent_administration_service.cpp",
    "source_code/login_service.cpp",
    "source_code/password_service.cpp",
    "source_code/session.cpp"
)

$targets = @(
    @{
        Name = "course_registration_business_rules_tests"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "automated_tests/course_registration_business_rules_tests.cpp")
    },
    @{
        Name = "teacher_and_administration_services_tests"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "automated_tests/teacher_and_administration_services_tests.cpp")
    },
    @{
        Name = "course_registration_console_demonstration"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/course_registration_console_demonstration.cpp")
    },
    @{
        Name = "teacher_and_administration_demonstration"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/teacher_and_administration_demonstration.cpp")
    },
    @{
        Name = "student_query_and_timetable_tests"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/student_query_and_timetable_services.cpp",
                    "automated_tests/student_query_and_timetable_tests.cpp")
    },
    @{
        Name = "student_query_demonstration"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/student_query_and_timetable_services.cpp",
                    "source_code/student_query_demonstration.cpp")
    },
    @{
        Name = "persistence_tests"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/student_query_and_timetable_services.cpp",
                    "source_code/persistence_service.cpp",
                    "automated_tests/persistence_tests.cpp")
        # GCC 8 的 std::filesystem 需要显式链接 stdc++fs；GCC 9+/MSVC 下这个库为空，可忽略。
        Extra = @("-lstdc++fs")
    },
    @{
        Name = "persistent_administration_tests"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/persistence_service.cpp",
                    "source_code/persistent_administration_service.cpp",
                    "automated_tests/persistent_administration_tests.cpp")
        Extra = @("-lstdc++fs")
    },
    @{
        Name = "student_interface_demonstration"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/student_query_and_timetable_services.cpp",
                    "source_code/persistence_service.cpp",
                    "source_code/persistent_registration_service.cpp",
                    "source_code/login_service.cpp",
                    "source_code/student_interface.cpp",
                    "source_code/student_interface_demonstration.cpp")
        Extra = @("-lstdc++fs")
    },
    @{
        Name = "student_interface_tests"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/student_query_and_timetable_services.cpp",
                    "source_code/persistence_service.cpp",
                    "source_code/persistent_registration_service.cpp",
                    "source_code/login_service.cpp",
                    "source_code/student_interface.cpp",
                    "automated_tests/student_interface_tests.cpp")
        Extra = @("-lstdc++fs")
    },
    @{
        Name = "student_empty_storage_tests"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/student_query_and_timetable_services.cpp",
                    "source_code/persistence_service.cpp",
                    "source_code/persistent_registration_service.cpp",
                    "source_code/login_service.cpp",
                    "source_code/student_interface.cpp",
                    "automated_tests/student_empty_and_storage_tests.cpp")
        Extra = @("-lstdc++fs")
    },
    @{
        Name = "student_flow_demonstration"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/student_query_and_timetable_services.cpp",
                    "source_code/persistence_service.cpp",
                    "source_code/persistent_registration_service.cpp",
                    "source_code/login_service.cpp",
                    "source_code/student_interface.cpp",
                    "source_code/student_flow_demonstration.cpp")
        Extra = @("-lstdc++fs")
    },
    @{
        Name = "login_service_tests"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/persistence_service.cpp",
                    "source_code/persistent_registration_service.cpp",
                    "source_code/login_service.cpp",
                    "automated_tests/login_service_tests.cpp")
        Extra = @("-lstdc++fs")
    },
    @{
        Name = "course_registration_http_server"
        Sources = $sessionSources + @(
            "source_code/student_http_routes.cpp",
            "source_code/student_http_server.cpp")
        Extra = $sodiumExtra
    },
    @{
        Name = "session_tests"
        Sources = $sessionSources + @("automated_tests/session_tests.cpp")
        Extra = $sodiumExtra
    },
    @{
        Name = "student_http_routes_tests"
        Sources = $sessionSources + @(
            "source_code/student_http_routes.cpp",
            "automated_tests/student_http_routes_tests.cpp")
        Extra = $sodiumExtra
    },
    @{
        Name = "student_http_smoke_seed"
        Sources = @("source_code/course_registration_business_rules.cpp",
                    "source_code/teacher_and_administration_services.cpp",
                    "source_code/persistence_service.cpp",
                    "source_code/login_service.cpp",
                    "source_code/password_service.cpp",
                    "automated_tests/student_http_smoke_seed.cpp")
        Extra = $sodiumExtra
    }
)

$failures = 0
foreach ($target in $targets) {
    $exe = Join-Path $build ($target.Name + ".exe")
    Write-Host ("`n=== build " + $target.Name + " ===") -ForegroundColor Cyan
    $extra = @()
    if ($target.ContainsKey("Extra")) { $extra = $target.Extra }
    & $gxx @common @($target.Sources) -o $exe @extra
    if ($LASTEXITCODE -ne 0) {
        Write-Host ("BUILD FAILED: " + $target.Name) -ForegroundColor Red
        $failures++
        continue
    }
    Write-Host ("OK: " + $exe)
}

$tests = @("course_registration_business_rules_tests",
           "teacher_and_administration_services_tests",
           "student_query_and_timetable_tests",
           "persistence_tests",
           "persistent_administration_tests",
           "login_service_tests",
           "student_interface_tests",
           "student_empty_storage_tests",
           "session_tests",
           "student_http_routes_tests")
foreach ($test in $tests) {
    $exe = Join-Path $build ($test + ".exe")
    if (-not (Test-Path $exe)) { continue }
    Write-Host ("`n=== run " + $test + " ===") -ForegroundColor Cyan
    & $exe
    if ($LASTEXITCODE -ne 0) {
        Write-Host ("TEST FAILED: " + $test) -ForegroundColor Red
        $failures++
    }
}

# 控制台演示的退出码回归：选课失败不能继续退课、保存失败要返回非 0。
Write-Host "`n=== run student flow demo regression ===" -ForegroundColor Cyan
$previousErrorAction = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'run_student_flow_demo_regression.ps1')
$demoRegressionCode = $LASTEXITCODE
$ErrorActionPreference = $previousErrorAction
if ($demoRegressionCode -ne 0) {
    Write-Host "DEMO REGRESSION FAILED" -ForegroundColor Red
    $failures++
}

# 学生端 HTTP 冒烟：启动服务、登录、查询、选课、退课、退出。
Write-Host "`n=== run student http api smoke ===" -ForegroundColor Cyan
$previousErrorAction = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'run_student_http_api.ps1')
$httpSmokeCode = $LASTEXITCODE
$ErrorActionPreference = $previousErrorAction
if ($httpSmokeCode -ne 0) {
    Write-Host "HTTP SMOKE FAILED" -ForegroundColor Red
    $failures++
}

Write-Host ""
if ($failures -eq 0) {
    Write-Host "ALL BUILD AND TESTS PASSED" -ForegroundColor Green
    exit 0
}
Write-Host ("FAILURES: " + $failures) -ForegroundColor Red
exit 1
