// 学生端 HTTP 服务入口（Zhang Yikai）
//
// 本文件只负责命令行、加载状态、静态页面和服务器生命周期。认证、会话、CSRF
// 和本人改密全部使用公共 SessionRuntime；学生业务路由在 student_http_routes.cpp。
//
// 启动顺序不能颠倒：
//   make_seed_context/initialize_storage -> SessionRuntime -> bind_session_runtime
//   -> register_auth_routes -> register_student_routes -> set_mount_point -> listen
// context 必须比 runtime 活得久，runtime 必须比服务器线程活得久。

#include "session.hpp"
#include "student_http_routes.hpp"

#include <charconv>
#include <iostream>
#include <string>

using namespace course_registration;

namespace {

void usage() {
    std::cerr << "用法：course_registration_http_server --state PATH "
                 "[--host 127.0.0.1] [--port 8080] [--web-root ./web] "
                 "[--demo-password PASSWORD] [--allowed-origin URL]\n"
                 "  --state 必须显式指定，服务器不会写入默认 data/state.json。\n"
                 "  --allowed-origin 是浏览器页面来源，默认 http://127.0.0.1:端口；\n"
                 "  用 --host localhost 或 0.0.0.0 访问时，请显式设置成实际页面地址。\n"
                 "  认证使用公共会话和状态文件里的 password_hash；--demo-password "
                 "仅为兼容旧脚本保留。\n"
                 "  未启用 COURSE_REGISTRATION_USE_SODIUM 的构建仍要求显式传 "
                 "--demo-password。\n";
}

bool parse_port(const std::string& text, int& port) {
    if (text.empty()) {
        return false;
    }
    int value = 0;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end || value < 1 ||
        value > 65535) {
        return false;
    }
    port = value;
    return true;
}

// 静态目录挂载失败和监听失败是两种问题：前者通常是 --web-root 写错，
// 后者通常是端口被占用。分开报错，冒烟脚本才能判断到底卡在哪一步。
bool mount_static_pages(httplib::Server& server, const std::string& web_root) {
    if (web_root.empty()) {
        return true;
    }
    // 页面含中文，统一按 UTF-8 返回，浏览器和 Invoke-WebRequest 才不会乱码。
    server.set_file_extension_and_mimetype_mapping("html", "text/html; charset=utf-8");
    server.set_file_extension_and_mimetype_mapping("css", "text/css; charset=utf-8");
    server.set_file_extension_and_mimetype_mapping(
        "js", "application/javascript; charset=utf-8");
    if (!server.set_mount_point("/", web_root)) {
        std::cerr << "静态页面挂载失败：--web-root 指向的目录不存在或不可读："
                  << web_root << "\n服务未启动，请检查工作目录与 --web-root。\n";
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::string host = "127.0.0.1";
    int port = 8080;
    std::string state_path;
    std::string web_root = "web";
    std::string demo_password;
    std::string allowed_origin;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--state" && i + 1 < argc) {
            state_path = argv[++i];
        } else if (argument == "--host" && i + 1 < argc) {
            host = argv[++i];
        } else if (argument == "--port" && i + 1 < argc) {
            if (!parse_port(argv[++i], port)) {
                usage();
                return 2;
            }
        } else if (argument == "--web-root" && i + 1 < argc) {
            web_root = argv[++i];
        } else if (argument == "--demo-password" && i + 1 < argc) {
            demo_password = argv[++i];
        } else if (argument == "--allowed-origin" && i + 1 < argc) {
            allowed_origin = argv[++i];
        } else {
            usage();
            return 2;
        }
    }
    if (state_path.empty() || port <= 0 || port > 65535) {
        usage();
        return 2;
    }
    if (allowed_origin.empty()) {
        // 监听地址和页面来源是两件事：--host 只决定绑定哪个网卡，
        // 默认仍按本机 127.0.0.1 + 端口校验登录来源。
        allowed_origin = "http://127.0.0.1:" + std::to_string(port);
    }

#ifndef COURSE_REGISTRATION_USE_SODIUM
    // 旧脚本在未启用 libsodium 时必须显式确认本地演示，避免误以为这是真实认证。
    // 现在登录本身统一走公共认证（校验 password_hash），这里保留这项显式确认。
    if (demo_password.empty()) {
        std::cerr << "未启用 libsodium：本地启动必须显式传 --demo-password。\n"
                     "公共认证只校验状态文件里的 password_hash，请先设置密码，"
                     "或按文档启用 COURSE_REGISTRATION_USE_SODIUM。\n";
        return 2;
    }
#endif

    StorageOptions storage;
    storage.path = state_path;
    SystemContext context = make_seed_context();
    const OperationResult initialized = initialize_storage(storage, context);
    if (initialized.code != ResultCode::Success) {
        std::cerr << "初始化失败：" << initialized.message << "\n";
        return 1;
    }

    try {
        SessionOptions session_options;
        session_options.allowed_origin = allowed_origin;
        // runtime 必须比 context 后构造、先析构；两者都在 main 的栈上。
        SessionRuntime runtime(context, storage, session_options);
        bind_session_runtime(runtime);

        httplib::Server server;
        // 公共认证同时安装内部异常兜底；学生路由不要再覆盖异常处理。
        runtime.register_auth_routes(server);
        http::register_student_routes(server);

        if (!mount_static_pages(server, web_root)) {
            return 1;
        }

        std::cout << "HTTP 服务监听 http://" << host << ":" << port << "\n";
        std::cout << "允许的页面来源：" << allowed_origin << "\n";
        std::cout << "数据文件：" << state_path << "\n";
        std::cout << "静态页面：" << web_root << "\n";
        if (!demo_password.empty()) {
            std::cout << "提示：--demo-password 不参与公共认证登录，"
                         "密码以状态文件中的 password_hash 为准。\n";
        }
        if (!server.listen(host, port)) {
            std::cerr << "监听失败：" << host << ":" << port
                      << "（端口可能已被占用）\n";
            return 1;
        }
    } catch (const std::exception& error) {
        std::cerr << "服务器启动失败：" << error.what() << "\n";
        return 1;
    }
    return 0;
}
