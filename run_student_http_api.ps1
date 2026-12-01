# 学生端 HTTP 接口冒烟检查（Zhang Yikai）
#
# 用法：powershell -ExecutionPolicy Bypass -File .\run_student_http_api.ps1
# 先运行 .\build_and_test.ps1 生成 build\course_registration_http_server.exe 和
# build\student_http_smoke_seed.exe。
#
# 服务器现在统一使用公共会话和状态文件里的 password_hash。本脚本先用
# student_http_smoke_seed 写入真实 Argon2id 密码，再启动服务器。
# 静态页面使用相对路径 web + -WorkingDirectory 仓库根目录，避免中文绝对路径
# 在文件挂载时导致 404。

param(
    [string]$ExePath = "",
    [string]$SeedExePath = "",
    [string]$WebRoot = "web"
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $ExePath) {
    $ExePath = Join-Path $root 'build\course_registration_http_server.exe'
}
if (-not $SeedExePath) {
    $SeedExePath = Join-Path $root 'build\student_http_smoke_seed.exe'
}
if (-not (Test-Path -LiteralPath $ExePath)) {
    throw "缺少 $ExePath，请先运行 .\build_and_test.ps1"
}
if (-not (Test-Path -LiteralPath $SeedExePath)) {
    throw "缺少 $SeedExePath，请先运行 .\build_and_test.ps1"
}

$dir = Join-Path $root 'build\student_http_demo'
if (Test-Path -LiteralPath $dir) {
    Remove-Item -LiteralPath $dir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$state = Join-Path $dir 'state.json'
$port = Get-Random -Minimum 18000 -Maximum 19000
$base = "http://127.0.0.1:$port"
$password = 'Demo2026!'
$newPassword = 'NewDemo2026!'

$script:failures = 0
function Check([bool]$ok, [string]$name) {
    if ($ok) {
        Write-Host "PASS: $name" -ForegroundColor Green
    } else {
        Write-Host "FAIL: $name" -ForegroundColor Red
        $script:failures++
    }
}

function Expect-HttpError([scriptblock]$action, [int]$expected) {
    try {
        & $action | Out-Null
        return $false
    } catch {
        return ($_.Exception.Response.StatusCode.value__ -eq $expected)
    }
}

# 返回 HTTP 状态码；连接失败返回 0。用来区分“端口没起来”和“起来了但页面 404”。
function Get-HttpStatus([string]$url) {
    try {
        $response = Invoke-WebRequest $url -UseBasicParsing -TimeoutSec 2
        return [int]$response.StatusCode
    } catch {
        if ($_.Exception.Response) {
            return [int]$_.Exception.Response.StatusCode.value__
        }
        return 0
    }
}

# 1. 非交互地准备真实密码哈希，避免在页面/服务器里写死演示口令。
& $SeedExePath --state $state --password $password | Out-Null
if ($LASTEXITCODE -ne 0) {
    throw "student_http_smoke_seed 失败（退出码 $LASTEXITCODE）"
}

$stdout = Join-Path $dir 'server.out.log'
$stderr = Join-Path $dir 'server.err.log'
$server = Start-Process -FilePath $ExePath -WorkingDirectory $root -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput $stdout -RedirectStandardError $stderr `
    -ArgumentList @('--state', $state, '--port', "$port", '--web-root', $WebRoot)
try {
    # 2. 启动检测：API 能返回状态码说明服务已启动；静态页 200 说明挂载成功。
    #    两者分开检查，页面 404 时不会误报成“服务没启动”。
    $serviceUp = $false
    $staticOk = $false
    for ($i = 0; $i -lt 60; $i++) {
        if ($server.HasExited) {
            break
        }
        if ((Get-HttpStatus "$base/api/auth/me") -gt 0) {
            $serviceUp = $true
        }
        if ((Get-HttpStatus "$base/student/index.html") -eq 200) {
            $staticOk = $true
            break
        }
        Start-Sleep -Milliseconds 200
    }
    if (-not $serviceUp -and -not $server.HasExited) {
        if ((Get-HttpStatus "$base/api/auth/me") -gt 0) {
            $serviceUp = $true
        }
    }
    # 静态目录挂载失败时服务器会在 listen 之前退出。读 stderr 区分
    # “根本起不来/端口没响应”和“--web-root 写错导致挂载失败”。
    $mountFailure = $false
    if (Test-Path -LiteralPath $stderr) {
        # 服务器按 UTF-8 写日志；Windows PowerShell 5.1 默认按 ANSI 读会把中文变乱码。
        $stderrText = Get-Content -LiteralPath $stderr -Raw -Encoding UTF8
        if ($stderrText -match '静态页面挂载失败') {
            $mountFailure = $true
        }
    }
    Check $serviceUp 'HTTP 服务已启动'
    Check $staticOk "静态页面挂载成功（--web-root $WebRoot）"
    if (-not $staticOk) {
        if (Test-Path -LiteralPath $stderr) {
            Write-Host '--- server stderr ---' -ForegroundColor Yellow
            Get-Content -LiteralPath $stderr -Encoding UTF8 | Write-Host
        }
        if ($mountFailure) {
            throw '静态页面挂载失败：服务器明确报告 --web-root 指向的目录不存在或不可读'
        }
        if (-not $serviceUp) {
            throw 'HTTP 服务未启动：端口没有响应，请检查 exe、--state 和端口参数'
        }
        throw '静态页面挂载失败：服务已启动但 /student/index.html 不是 200，请检查 --web-root 和服务器工作目录'
    }

    # 3. 公共认证：登录必须带同源 Origin；错误密码 401。
    Check (Expect-HttpError { Invoke-RestMethod "$base/api/courses?keyword=SE" } 401) `
        '未登录访问课程接口返回 401'
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/auth/login" -Method Post -ContentType 'application/json' `
            -Headers @{ 'Origin' = $base } `
            -Body (ConvertTo-Json @{ account_number = 'S2023001'; password = 'wrong' } -Compress)
    } 401) '错误密码返回 401'

    $login = Invoke-RestMethod "$base/api/auth/login" -Method Post `
        -ContentType 'application/json' -Headers @{ 'Origin' = $base } `
        -Body (ConvertTo-Json @{ account_number = 'S2023001'; password = $password } -Compress) `
        -SessionVariable session
    $csrf = $login.data.csrf_token
    Check ($login.code -eq 'Success' -and $login.data.user.role -eq 'Student') `
        '真实 password_hash 登录成功'

    $me = Invoke-RestMethod "$base/api/auth/me" -WebSession $session
    Check ($me.code -eq 'Success' -and $me.data.user.account_number -eq 'S2023001') `
        '/api/auth/me 返回当前学生'

    $found = Invoke-RestMethod "$base/api/courses?keyword=SE" -WebSession $session
    Check ($found.code -eq 'Success' -and $found.data.Count -ge 1) `
        '搜索 SE 返回课程'
    $hasMeetings = $false
    foreach ($view in $found.data) {
        foreach ($class in $view.teaching_classes) {
            if ($class.meetings.Count -ge 1 -and $class.meetings[0].room) {
                $hasMeetings = $true
            }
        }
    }
    Check $hasMeetings '课程列表返回上课时间与地点'

    $empty = Invoke-RestMethod "$base/api/courses?keyword=ZZZ_NOT_EXIST" -WebSession $session
    Check ($empty.code -eq 'Success' -and $empty.data.Count -eq 0) `
        '无匹配搜索返回空列表'

    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/courses?teacher_id=100junk" -WebSession $session
    } 400) 'teacher_id 带后缀返回 400'
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/courses?credits=999999999999999999999999" -WebSession $session
    } 400) 'credits 溢出返回 400'
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/courses/1junk" -WebSession $session
    } 400) '课程路径编号带后缀返回 400'
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/classes/999999999999999999999999/seats" -WebSession $session
    } 400) '教学班路径编号溢出返回 400'

    $headers = @{ 'X-CSRF-Token' = $csrf }
    # 非法 JSON 不能改动数据：先记录当前 active 数，发几个错误正文再核对。
    $before = Invoke-RestMethod "$base/api/me/enrollments" -WebSession $session
    Check ($before.data.credits -eq 0 -and $before.data.credit_limit -ge 1) `
        '空课表学分 0，上限来自实际配置'
    foreach ($body in @(
        '{"teaching_class_id":10} trailing',
        '{"teaching_class_id":10,"teaching_class_id":11}',
        '{"teaching_class_id":10,"extra":1}',
        '{"teaching_class_id":"10"}',
        '{"teaching_class_id":999999999999999999999999}'
    )) {
        Check (Expect-HttpError {
            Invoke-RestMethod "$base/api/me/enrollments" -Method Post -WebSession $session `
                -Headers $headers -ContentType 'application/json' -Body $body
        } 400) "非法正文被拒绝：$body"
    }
    $afterInvalid = Invoke-RestMethod "$base/api/me/enrollments" -WebSession $session
    Check ($afterInvalid.data.active -eq $before.data.active -and
           $afterInvalid.data.credits -eq $before.data.credits) `
        '非法正文没有改动选课数据'

    $enrolled = Invoke-RestMethod "$base/api/me/enrollments" -Method Post `
        -WebSession $session -Headers $headers -ContentType 'application/json' `
        -Body '{"teaching_class_id":10}'
    Check ($enrolled.code -eq 'Success') '选课成功'

    $timetable = Invoke-RestMethod "$base/api/me/timetable" -WebSession $session
    Check ($timetable.code -eq 'Success' -and $timetable.data.Count -eq 1 -and
           $timetable.data[0].teaching_class_id -eq 10) '课表出现班 10'

    $mine = Invoke-RestMethod "$base/api/me/enrollments" -WebSession $session
    Check ($mine.data.active -eq 1 -and $mine.data.dropped -eq 0) `
        '我的选课统计为 active 1 / dropped 0'
    Check ($mine.data.credits -eq 3 -and
           $mine.data.credit_limit -eq $before.data.credit_limit) `
        "选课后学分为 3 / 上限 $($before.data.credit_limit)"

    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/me/enrollments" -Method Post -WebSession $session `
            -Headers $headers -ContentType 'application/json' `
            -Body '{"teaching_class_id":10}'
    } 409) '重复选课返回 409'

    # 用全新会话测试缺少 CSRF：PowerShell 的 -Headers 会留在会话里，
    # 复用刚才带过 X-CSRF-Token 的会话测不出问题。
    $freshSession = $null
    Invoke-RestMethod "$base/api/auth/login" -Method Post `
        -ContentType 'application/json' -Headers @{ 'Origin' = $base } `
        -Body (ConvertTo-Json @{ account_number = 'S2023001'; password = $password } -Compress) `
        -SessionVariable freshSession | Out-Null
    $csrfStatus = 0
    try {
        Invoke-RestMethod "$base/api/me/enrollments" -Method Post -WebSession $freshSession `
            -ContentType 'application/json' -Body '{"teaching_class_id":10}' | Out-Null
    } catch {
        $csrfStatus = $_.Exception.Response.StatusCode.value__
    }
    Check ($csrfStatus -eq 403) "缺少 CSRF Token 的写请求返回 403（实际 $csrfStatus）"

    # 4. 公共改密接口：非法输入 400，成功后撤销全部旧会话。
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/auth/password" -Method Put -WebSession $session `
            -Headers $headers -ContentType 'application/json' `
            -Body (ConvertTo-Json @{ current_password = 'wrong'; new_password = $newPassword } -Compress)
    } 400) '当前密码错误的改密返回 400'
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/auth/password" -Method Put -WebSession $session `
            -Headers $headers -ContentType 'application/json' `
            -Body (ConvertTo-Json @{ current_password = $password; new_password = 'short' } -Compress)
    } 400) '新密码不合规则的改密返回 400'

    $changed = Invoke-RestMethod "$base/api/auth/password" -Method Put -WebSession $session `
        -Headers $headers -ContentType 'application/json' `
        -Body (ConvertTo-Json @{ current_password = $password; new_password = $newPassword } -Compress)
    Check ($changed.code -eq 'Success') '改密成功'
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/me/timetable" -WebSession $session
    } 401) '改密成功后旧会话被撤销'
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/auth/login" -Method Post -ContentType 'application/json' `
            -Headers @{ 'Origin' = $base } `
            -Body (ConvertTo-Json @{ account_number = 'S2023001'; password = $password } -Compress)
    } 401) '旧密码不能再登录'

    $newLogin = Invoke-RestMethod "$base/api/auth/login" -Method Post `
        -ContentType 'application/json' -Headers @{ 'Origin' = $base } `
        -Body (ConvertTo-Json @{ account_number = 'S2023001'; password = $newPassword } -Compress) `
        -SessionVariable newSession
    Check ($newLogin.code -eq 'Success') '新密码可以登录'
    $newHeaders = @{ 'X-CSRF-Token' = $newLogin.data.csrf_token }

    $dropped = Invoke-RestMethod "$base/api/me/enrollments/10" -Method Delete `
        -WebSession $newSession -Headers $newHeaders
    Check ($dropped.code -eq 'Success') '退课成功'

    $timetableAfter = Invoke-RestMethod "$base/api/me/timetable" -WebSession $newSession
    Check ($timetableAfter.data.Count -eq 0) '退课后课表为空'

    $mineAfter = Invoke-RestMethod "$base/api/me/enrollments" -WebSession $newSession
    Check ($mineAfter.data.active -eq 0 -and $mineAfter.data.dropped -eq 1) `
        '退课后统计为 active 0 / dropped 1'
    Check ($mineAfter.data.credits -eq 0 -and
           $mineAfter.data.credit_limit -eq $before.data.credit_limit) `
        '退课后 Active 学分为 0，Dropped 不计入'

    $page = Invoke-WebRequest "$base/student/index.html" -UseBasicParsing
    Check ($page.StatusCode -eq 200 -and $page.Content.Contains('学生登录')) `
        '学生页面可访问'

    # 页面回归的静态守卫：登录成功后必须先清除 sessionExpired，再请求
    # /api/auth/me；顺序反了会重现“登录 200 但页面仍停在失效提示”的问题。
    $appJs = [IO.File]::ReadAllText((Join-Path $root 'web\student\app.js'),
                                     [Text.UTF8Encoding]::new($false))
    $loginAt = $appJs.IndexOf("await request('/api/auth/login'")
    $clearAt = $appJs.IndexOf('sessionExpired = false;', $loginAt)
    $loadMeAt = $appJs.IndexOf('await loadMe();', $loginAt)
    Check ($loginAt -ge 0 -and $clearAt -gt $loginAt -and
           $loadMeAt -gt $clearAt) `
        '登录成功后先清除会话失效标记，再查询当前身份'

    $logout = Invoke-RestMethod "$base/api/auth/logout" -Method Post `
        -WebSession $newSession -Headers $newHeaders
    Check ($logout.code -eq 'Success') '退出登录成功'
    Check (Expect-HttpError {
        Invoke-RestMethod "$base/api/me/timetable" -WebSession $newSession
    } 401) '退出后旧会话被拒绝'
} finally {
    if ($server -and -not $server.HasExited) {
        Stop-Process -Id $server.Id -Force
    }
}

# 3. --host localhost 时，登录来源必须和 --allowed-origin 一致：
#    监听地址决定绑定哪个网卡，页面来源决定 Origin 校验，两者不能混为一谈。
$originPort = $port + 1
$originBase = "http://localhost:$originPort"
$originState = Join-Path $dir 'state-origin.json'
& $SeedExePath --state $originState --password $password | Out-Null
$originServer = Start-Process -FilePath $ExePath -WorkingDirectory $root -WindowStyle Hidden -PassThru `
    -RedirectStandardOutput (Join-Path $dir 'origin.out.log') `
    -RedirectStandardError (Join-Path $dir 'origin.err.log') `
    -ArgumentList @('--state', $originState, '--port', "$originPort",
                    '--web-root', $WebRoot, '--host', 'localhost',
                    '--allowed-origin', $originBase)
try {
    $originUp = $false
    for ($i = 0; $i -lt 60; $i++) {
        if ($originServer.HasExited) {
            break
        }
        if ((Get-HttpStatus "$originBase/api/auth/me") -gt 0) {
            $originUp = $true
            break
        }
        Start-Sleep -Milliseconds 200
    }
    Check $originUp '--host localhost 服务已启动'
    if ($originUp) {
        $matching = Invoke-RestMethod "$originBase/api/auth/login" -Method Post `
            -ContentType 'application/json' -Headers @{ 'Origin' = $originBase } `
            -Body (ConvertTo-Json @{ account_number = 'S2023001'; password = $password } -Compress)
        Check ($matching.code -eq 'Success') '匹配 allowed-origin 的 localhost 登录成功'

        Check (Expect-HttpError {
            Invoke-RestMethod "$originBase/api/auth/login" -Method Post `
                -ContentType 'application/json' `
                -Headers @{ 'Origin' = "http://127.0.0.1:$originPort" } `
                -Body (ConvertTo-Json @{ account_number = 'S2023001'; password = $password } -Compress)
        } 403) '错误来源仍被拒绝'
    }
} finally {
    if ($originServer -and -not $originServer.HasExited) {
        Stop-Process -Id $originServer.Id -Force
    }
}

if ($script:failures -eq 0) {
    Write-Host 'ALL STUDENT HTTP CHECKS PASSED' -ForegroundColor Green
    exit 0
}
Write-Host ("FAILURES: " + $script:failures) -ForegroundColor Red
exit 1
