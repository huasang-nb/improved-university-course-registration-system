# 学生端 HTTP 接口与页面（Zhang Yikai）

本阶段把学生端 HTTP 服务接入公共会话（`header_files/session.hpp`），学生业务
只保留课程、课表、选退课；登录、退出、当前用户和本人改密全部由公共认证提供。

```
公共认证 / 会话 / CSRF
  → 课程搜索 / 详情 / 名额 → 课表 / 我的选课 → 选课 / 退课
  → 静态学生页面
```

## 文件

| 文件 | 作用 |
|---|---|
| `source_code/student_http_routes.cpp` | 学生业务路由，统一使用 `require_session`、`require_csrf`、`with_business_lock` |
| `header_files/student_http_routes.hpp` | `course_registration::http::register_student_routes` 声明 |
| `source_code/student_http_server.cpp` | 命令行、加载状态、创建 `SessionRuntime`、注册公共认证 + 学生路由、静态页面 |
| `source_code/session.cpp`、`header_files/session.hpp` | 公共会话、登录、退出、`PUT /api/auth/password` |
| `third_party/nlohmann/nlohmann/json.hpp` | 严格 JSON 解析（对象、重复字段、未知字段、类型、上限） |
| `web/student/index.html`、`app.js`、`style.css` | 学生页面 |
| `run_student_http_api.ps1` | HTTP 冒烟脚本（真实密码登录、非法输入、改密撤销会话） |
| `automated_tests/student_http_routes_tests.cpp` | 学生路由回归测试 |
| `automated_tests/student_http_smoke_seed.cpp` | 冒烟脚本专用：给测试状态文件写真实 Argon2id 哈希 |

学生服务不再注册任何 `/api/auth/*`，也不再保存会话表、业务锁或本地改密实现。
`main` 的顺序固定为：加载状态 → 构造 `SessionRuntime` → `bind_session_runtime`
→ `register_auth_routes` → `register_student_routes` → 挂载静态目录 → `listen`。

## 构建与运行

```powershell
# Debug 或 Release；两种配置都链接 Release 版 libsodium.dll
.\build_and_test.ps1
.\build_and_test.ps1 -Configuration Release

# 准备一个独立状态文件并写入真实密码哈希（冒烟脚本内部也会这样做）
.\build\student_http_smoke_seed.exe --state build\http_demo\state.json --password Demo2026!

.\build\course_registration_http_server.exe `
    --state build\http_demo\state.json `
    --port 8080 `
    --web-root web `
    --allowed-origin http://127.0.0.1:8080
```

浏览器打开 <http://127.0.0.1:8080/student/index.html>。

- `--state` 必须显式指定，不会写默认 `data/state.json`；
- `--allowed-origin` 是浏览器页面来源，决定登录时的 Origin 校验；默认
  `http://127.0.0.1:端口`。用 `--host localhost` 或 `0.0.0.0` 访问时，要显式设成
  实际页面地址（例如 `http://localhost:8080`），不能把监听地址直接当页面来源；
- 公共认证只校验状态文件里的 `password_hash`。`--demo-password` 参数仅为兼容旧
  脚本保留，不再参与登录；
- 未定义 `COURSE_REGISTRATION_USE_SODIUM` 的构建仍要求显式传
  `--demo-password`（保留旧本地演示入口的确认行为），但登录仍然走公共认证；
- 静态页面挂载失败（目录不存在或不可读）时服务器在 `listen` 之前退出，
  与“端口没起来”分开报错。

## 接口

除登录外，所有学生接口都先调用 `require_session`；写请求
（`POST`、`DELETE`）再加 `require_csrf`。响应统一为：

```json
{ "code": "Success", "message": "...", "data": null }
```

成功时空列表为 `[]`，失败时 `data` 为 `null`。

| 方法 | 路径 | 说明 |
|---|---|---|
| POST | `/api/auth/login` | 公共认证；同源 Origin/Referer；成功返回 `user`、`csrf_token` 并下发 Cookie |
| GET | `/api/auth/me` | 公共认证；当前身份与 `csrf_token` |
| POST | `/api/auth/logout` | 公共认证；需要 CSRF；删除会话并清 Cookie |
| PUT | `/api/auth/password` | 公共认证；需要 CSRF；学生页面改密表单调用它 |
| GET | `/api/courses?keyword=&course_code=&credits=&teacher_id=` | 课程搜索（空结果返回 `[]`） |
| GET | `/api/courses/{id}` | 课程详情（含教学班、上课时间、地点、余量） |
| GET | `/api/classes/{id}/seats` | 教学班容量、人数、余量 |
| GET | `/api/me/timetable` | 当前学生课表 |
| GET | `/api/me/enrollments` | `active`、`dropped`、`credits`、`credit_limit`、`records` |
| POST | `/api/me/enrollments` | `{teaching_class_id}`；需要 CSRF；成功 `data` 为 `null` |
| DELETE | `/api/me/enrollments/{class_id}` | 需要 CSRF；内部保留 Dropped 历史 |

`credits` 只累计当前学生 **Active** 记录对应课程的学分，Dropped 历史不计入；
`credit_limit` 读取实际配置的 `RegistrationRule::maximum_credits`，不写死。
登录、重新打开页面、选课、退课和手动刷新都会重新计算。

### 请求校验

- 请求体只接受 JSON 对象；正文上限 64 KiB；
- 拒绝 trailing 内容、重复字段、未知字段、缺失字段和类型错误；
- `teaching_class_id` 必须是正整数且不超过 `int` 范围；
- `teacher_id`、`credits` 必须整段是数字，`100junk`、空串和溢出都拒绝；
- 路径编号必须是完整正整数；`1junk`、`0`、超大数字都返回 400 JSON；
- 以上非法输入一律 `400 InvalidInput`，且在任何业务写操作之前拒绝，
  不会改动选课数据或状态文件。

### 状态码

| HTTP | 场景 |
|---|---|
| 200 | 查询/修改成功，搜索为空也是 200 |
| 400 | JSON、编号或查询参数非法；停用教师直接选课；改密输入非法 |
| 401 | 未登录、密码错误、会话失效 |
| 403 | 非学生角色、CSRF 校验失败 |
| 404 | 课程、教学班或有效选课记录不存在 |
| 409 | 重复选课、时间冲突、满班、学分超限、选课关闭 |
| 500 | 文件保存失败或内部数据异常 |

### 公共改密

`PUT /api/auth/password` 使用 `{current_password, new_password}`，由公共运行时
完成当前密码校验、Argon2id 计算、保存和会话撤销：

- 新密码至少 8 位，只允许 33 至 126 的可见 ASCII，且必须同时包含大写、小写、
  数字；空格、中文和中文标点都拒绝；
- 失败时原密码、原会话和文件都保持不变；
- 成功后返回 200，同时撤销该账号全部旧会话并清 Cookie；页面显示
  “密码修改成功，请重新登录”后回登录页，不再请求 `/api/auth/me` 判断。

## 业务锁与数据

- 公共运行时用同一把锁保护会话表和 `SystemContext` 读写；
- 学生的查询和选退课都通过 `with_business_lock` 执行；
- 选退课使用 `LockedServices::registration_service()`；查询在同一个锁内使用
  `LockedServices::context()`，不把引用带出回调；
- 选课继续走 `PersistentRegistrationService`（副本执行、保存成功才发布）；
- 公共/学生代码不使用本地会话表或第二把业务锁。

## 停用教师

- “可选课程”列表已过滤停用教师的教学班；
- `PersistentRegistrationService::enroll` 在写选课记录前再次检查教学班教师的
  `account_active`，直接 POST 停用教师的班返回 `400 InvalidInput`，消息说明原因，
  且不保存任何数据；
- 已有选课、历史和课表保留；退课不受教师停用影响。
- **生效点**：停用保存成功后的下一个请求立即生效；列表过滤和 `enroll` 都直接读
  实时 `account_active`，没有缓存，也不等下一轮。
- **停用班仍可维护**：管理员可以继续修改该教学班的时间和容量，容量不得低于
  有效选课人数（`CapacityBelowEnrollment`），教师/教室时段冲突检查照常执行。
  但把教学班改派或新指派给停用教师仍被拒绝，选课资格不恢复。

## 页面

- 页面加载先请求 `/api/auth/me`；未登录显示登录表单；
- 搜索、课表、我的选课都有空状态提示；
- 课程列表展示上课时间、地点（`details` 展开）；
- 选课/退课成功或失败后，按当前搜索关键词重新拉课程列表，更新余量，再刷新
  课表和我的选课；
- 修改密码表单包含“确认新密码”；前端先检查必填、两次一致和新密码规则，
  最终仍以服务器 200/错误为准；成功后回登录页；
- 使用 `textContent` 显示课程名与错误信息，避免把返回文本当 HTML；
- 已登录请求收到 `401 AuthenticationRequired` 时，清理 CSRF、隐藏学生区、显示
  登录表单并提示“登录已失效，请重新登录”；403/409/500 仍按普通业务错误处理。

### 会话失效后的重新登录（页面回归清单）

1. 正常登录 → 另一个会话改密导致当前会话失效 → 页面出现“登录已失效，请重新登录”
   → 用新密码登录 → 进入学生区，查询、选课、退课恢复正常；
2. 失效后先输错密码（登录框提示“登录失败”）→ 再输正确密码 → 能进入学生区；
3. 触发 403/409/500（CSRF 缺失、重复选课、满班等）→ 学生区保持，不误显示
   “登录已失效”；
4. 正常改密成功 → 提示“密码修改成功，请重新登录” → 新密码登录正常。

`login()` 只在登录接口返回 200 后才清除 `sessionExpired`，再请求 `/api/auth/me`；
不提前清除，也不在密码错误时清除。

## 冒烟检查

```powershell
powershell -ExecutionPolicy Bypass -File .\run_student_http_api.ps1
```

脚本用 `-WorkingDirectory` 指向仓库根目录、`--web-root web` 相对路径启动服务器，
并区分“服务未启动”和“静态页面挂载失败”。覆盖：服务启动与静态页面、未登录 401、
错误密码 401、真实 `password_hash` 登录、`/api/auth/me`、搜索命中/空结果、
上课时间地点、查询参数与路径编号非法 400、非法正文不改数据、选课、课表、
我的选课统计、重复选课 409、缺少 CSRF 403、改密非法输入 400、改密成功、
旧会话撤销、旧密码不能登录、新密码登录、退课、退课后课表与统计变化、退出后
旧会话 401。

## 测试边界

`student_http_routes_tests` 还会验证停用教师直接选课被拒且状态文件不变、
已有课表保留、退课仍可用。公共会话和改密的完整回归仍以
`session_tests`（389 checks）为准。
