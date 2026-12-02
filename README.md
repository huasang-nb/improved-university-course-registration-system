# Team 4 大学选课系统

2026-12-02 阶段整合候选，分支 `integration/team4-http-20261202`。当前仍在本地审查，未推送，也未合入个人或组织 main。

## 本次整合

| 成员 | 本次接入提交 | 主要内容 |
|---|---|---|
| Zhang Yuhua | `c7c5080` | 选退课公共服务、密码与会话、保存失败处理 |
| Zhang Yikai | `2b566c1` | 学生查询、选退课 HTTP、学生页面、共享持久化 |
| Zhu Ziliang | `3b24ff4` | 教师和管理员业务、HTTP、页面及失败路径回归 |

采用合并提交保留三人的历史。学生、教师、管理员现在共用一个 `http_team4_web_server`、一个 `SessionRuntime` 和一个 `SystemContext`，通过同一登录页自动识别身份。旧 README 的阶段记录保留在 [历史说明](documentation/README_before_integration_20261202.md)，其中旧测试数和“待接入”状态不代表当前版本。

## 构建与运行

已验证环境：Windows x64、MSVC 2022、CMake、Node.js，以及 libsodium 1.0.20 官方动态包。Node.js 用于两项页面脚本回归；缺少它时 CMake 不注册这两项，不能沿用下表的总数。

```powershell
# 完整构建和测试。SodiumRoot 指向包含 x64/Debug/v143/dynamic 的目录。
.\build_and_test.ps1 -SodiumRoot C:\path\to\libsodium
.\build_and_test.ps1 -Configuration Release -SodiumRoot C:\path\to\libsodium

# 不启用密码与会话时，仍可验证基础业务与持久化。
.\build_and_test.ps1 -WithoutSession

# 使用已构建的 Debug 程序启动一份新的本机演示。
.\start_team4_demo.ps1
```

演示默认地址为 `http://127.0.0.1:18080/login.html`。学生 `S2023001` / `S2023002`，教师 `T2015007`，管理员 `A2020001`；演示密码均为 `Demo2026!`。这些都是虚构数据。每次启动创建独立的 `build/demo-*` 目录，脚本输出进程号、停止命令和数据位置。端口占用时先结束已有演示，或通过 `-Port` 换端口。

若程序在其他位置，传入 `-BinaryDirectory <包含 exe 和 libsodium.dll 的目录>`。修改程序后重新构建前先停止服务器，否则 Windows 可能因 exe 正在使用而拒绝链接。

真实账号不使用演示脚本。先准备已有数据文件，再使用 `password_setup` 隐藏输入设置密码；操作该文件时停止使用它的服务器。完整运行入口为：

```powershell
.\build\integration\Debug\http_team4_web_server.exe --state data\state.json --port 8080 --web-root web
```

服务器不会自行创建缺失的数据文件。默认只监听 `127.0.0.1`。浏览器地址必须和 `--allowed-origin` 一致；不指定时采用 `http://127.0.0.1:<port>`。本轮验证本机 HTTP 演示，不代表已完成公网 HTTPS 部署。

## 当前验证结果

| 配置 | Debug | Release |
|---|---|---|
| 默认构建 | 16 项通过 | 14 项通过，2 项跳过 |
| libsodium + 公共会话 | 22 项通过 | 20 项通过，2 项跳过 |

两项旧测试使用 `assert`，Release 下检查会被编译掉，因此明确标为 Skipped，由 Debug 实际执行，不计入 Release 通过数。

三端 HTTP 联动 207 项、学生 HTTP 487 项、公共会话 389 项、密码服务 67 项、选退课存储 594 项（10 个场景）均通过。新增页面脚本回归 33 项，另有原文本转义回归 18 项。详细覆盖与浏览器检查边界见 [整合验收记录](documentation/integration_acceptance_20261202.md)。

## 共享数据与已确认规则

- 写操作在同一业务锁内重新核对身份，先在副本执行业务，保存成功后再发布；人数、余量与课表从有效选课记录派生。
- 同一课程重复选择、时间冲突、学分超限、满班和选课时段限制由后端检查；页面显示当前已选学分和上限。
- 教师停用保存成功后，后续新选课请求立即受限：列表隐藏其班级，直接提交班号也拒绝；已有记录和课表保留，仍可按原规则退课。
- 管理员可以继续维护停用教师原班的时间和容量，人数与冲突检查保留；维护不会恢复选课资格，改派给启用教师后才恢复。
- 新密码至少 8 个可见 ASCII 字符，必须含大写、小写和数字，可用半角符号，不允许中文或空白。本人改密保存成功后撤销该账号全部旧会话。

首次登录强制改密、管理员在线重置他人密码和管理员账号维护页面仍不在本轮范围。正式项目三份 PROJECT 记录继续按人工确认流程更新。

## 资料

- [18 分钟汇报草稿与操作演示](documentation/presentation_plan_20261202.md)
- [教师与管理员接口](documentation/http_teacher_admin.md)
- [密码与构建说明](documentation/account_onboarding_and_libsodium_build.md)
- [第三方依赖与许可证](third_party/README.md)

`header_files/` 和 `source_code/` 放 C++ 接口与实现；`automated_tests/` 放自动化测试；`web/` 放三端页面；`documentation/` 保留接口、验收和阶段资料。真实状态、密码、会话和构建产物不得提交。