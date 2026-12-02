# 每次演示建立一个新目录，只使用虚构账号，不覆盖上次操作的数据。
param(
    [string]$BinaryDirectory = '',
    [ValidateRange(1, 65535)][int]$Port = 18080
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if (-not $BinaryDirectory) {
    $BinaryDirectory = Join-Path $root 'build/integration/Debug'
}
$binaries = (Resolve-Path -LiteralPath $BinaryDirectory).Path
$server = Join-Path $binaries 'http_team4_web_server.exe'
$seed = Join-Path $binaries 'student_http_smoke_seed.exe'
foreach ($program in @($server, $seed)) {
    if (-not (Test-Path -LiteralPath $program)) {
        throw "找不到程序：$program。请先启用会话和 libsodium 构建。"
    }
}

# 先确认端口可用，避免新建数据后才发现已有服务器正在运行。
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $Port)
try {
    $listener.Start()
} finally {
    $listener.Stop()
}
$suffix = [Guid]::NewGuid().ToString('N').Substring(0, 6)
$relative = 'build/demo-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '-' + $suffix
$directory = Join-Path $root $relative
New-Item -ItemType Directory -Path $directory | Out-Null
$state = $relative + '/state.json'
Push-Location -LiteralPath $root
try {
    # 这些口令只属于本机演示账号。真实账号应使用隐藏输入的 password_setup 工具。
    foreach ($account in @('S2023001', 'S2023002', 'T2015007', 'A2020001')) {
        & $seed --state $state --password 'Demo2026!' --account $account
        if ($LASTEXITCODE -ne 0) {
            throw "演示数据初始化失败：$account。目录已保留，服务器未启动。"
        }
    }
    $process = Start-Process -FilePath $server -WindowStyle Hidden -PassThru `
        -WorkingDirectory $root `
        -ArgumentList @('--state', $state, '--port', "$Port", '--web-root', 'web') `
        -RedirectStandardOutput (Join-Path $directory 'server.out.log') `
        -RedirectStandardError (Join-Path $directory 'server.err.log')
    Set-Content -LiteralPath (Join-Path $directory 'server.pid') -Value $process.Id
    Write-Host "演示地址：http://127.0.0.1:$Port/login.html"
    Write-Host '学生 S2023001 / S2023002；教师 T2015007；管理员 A2020001。演示密码均为 Demo2026!。'
    Write-Host "本次数据：$directory"
    Write-Host "结束演示时运行：Stop-Process -Id $($process.Id)"
} finally {
    Pop-Location
}
