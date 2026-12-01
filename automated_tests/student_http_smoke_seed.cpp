// 学生 HTTP 冒烟脚本专用：准备独立状态文件，并写入真实 Argon2id 密码哈希。
//
// 服务器现在统一使用公共认证，登录只认状态文件里的 password_hash。
// 这个工具只给冒烟脚本使用，不挂在服务器启动路径上，避免正式运行被固定口令影响。
// 用法：student_http_smoke_seed --state PATH --password PASSWORD [--account S2023001]

#include "password_service.hpp"
#include "persistence_service.hpp"

#include <sodium.h>

#include <iostream>
#include <string>

using namespace course_registration;

int main(int argc, char** argv) {
    std::string state_path;
    std::string password;
    std::string account = "S2023001";
    for (int index = 1; index < argc; ++index) {
        const std::string argument = argv[index];
        if (argument == "--state" && index + 1 < argc) {
            state_path = argv[++index];
        } else if (argument == "--password" && index + 1 < argc) {
            password = argv[++index];
        } else if (argument == "--account" && index + 1 < argc) {
            account = argv[++index];
        } else {
            std::cerr << "用法：student_http_smoke_seed --state PATH --password PASSWORD "
                         "[--account S2023001]\n";
            return 2;
        }
    }
    if (state_path.empty() || password.empty()) {
        std::cerr << "用法：student_http_smoke_seed --state PATH --password PASSWORD "
                     "[--account S2023001]\n";
        return 2;
    }
    if (sodium_init() < 0) {
        std::cerr << "libsodium 初始化失败\n";
        return 1;
    }
    StorageOptions storage;
    storage.path = state_path;
    storage.create_dirs = true;
    SystemContext context = make_seed_context();
    OperationResult result = initialize_storage(storage, context);
    if (result.code != ResultCode::Success) {
        std::cerr << "初始化状态失败：" << result.message << "\n";
        return 1;
    }
    result = set_account_password(context, storage, account, password, true);
    if (result.code != ResultCode::Success) {
        std::cerr << "设置密码失败：" << result.message << "\n";
        return 1;
    }
    std::cout << "已为 " << account << " 写入真实密码哈希。\n";
    return 0;
}
