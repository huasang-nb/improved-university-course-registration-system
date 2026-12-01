#pragma once

#include <httplib.h>

namespace course_registration {
namespace http {

// 学生业务路由（课程搜索/详情/名额、课表、我的选课、选课/退课）。
//
// 调用前必须先完成三件事：
//   1. 构造 SessionRuntime 并 bind_session_runtime；
//   2. 调用 SessionRuntime::register_auth_routes 注册公共 /api/auth/*；
//   3. 保证 runtime 和 SystemContext 活到服务器完全停止。
// 本函数只注册学生业务路由，不会再注册任何 /api/auth/* 或自建会话。
void register_student_routes(httplib::Server& server);

}  // namespace http
}  // namespace course_registration
