// 学生 HTTP 路由回归测试（Zhang Yikai）。
//
// 用真实本机 HTTP 连接启动一个同时挂载公共认证和学生路由的服务器，覆盖：
//   * 未登录、角色不符、缺少 CSRF；
//   * 非法 JSON、trailing 内容、重复字段、未知字段、缺失/类型错误、超大正文；
//   * teaching_class_id 非正整数、超过 int、路径编号带后缀/溢出；
//   * 查询参数 teacher_id/credits 带后缀或溢出；
//   * 停用教师后直接选课被拒且数据不变，已有课表/选课保留、退课仍可用；
//   * 公共改密接口的非法输入、真实密码登录、成功后撤销该账号全部会话。

#include "session.hpp"
#include "student_http_routes.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace course_registration;
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

int checks = 0;

void require(bool ok, const std::string& message) {
    ++checks;
    if (!ok) {
        throw std::runtime_error(message);
    }
}

std::string read_file(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    require(bool(input), "cannot read test file");
    return {std::istreambuf_iterator<char>(input),
            std::istreambuf_iterator<char>()};
}

void expect(const httplib::Result& result, int status, const char* code) {
    require(bool(result),
            "HTTP request failed before receiving a response: " +
                httplib::to_string(result.error()));
    require(result->status == status, "unexpected HTTP status: " + result->body);
    const json body = json::parse(result->body);
    require(body.at("code") == code, "unexpected response code: " + result->body);
    require(result->get_header_value("Content-Type").find("application/json") !=
                std::string::npos,
            "response is not JSON");
    if (status != 200) {
        require(body.at("data").is_null(), "failure leaked response data");
    }
}

struct Browser {
    std::string cookie;
    std::string csrf;

    httplib::Headers headers(bool write = false) const {
        httplib::Headers result{{"Cookie", cookie}};
        if (write) {
            result.emplace("X-CSRF-Token", csrf);
        }
        return result;
    }
};

class Fixture {
public:
    Fixture()
        : root(fs::temp_directory_path() /
               ("team4_student_http_" +
                std::to_string(std::chrono::steady_clock::now()
                                   .time_since_epoch()
                                   .count()))),
          context(make_seed_context()),
          storage{(root / "state.json").string(), false} {
        fs::create_directories(root);
        // 公共认证只认 password_hash。测试直接通过密码服务写入真实 Argon2id 哈希，
        // 不使用 password_setup 的交互式控制台。
        for (const char* account :
             {"S2023001", "S2023002", "T2015007", "A2020001"}) {
            require(set_account_password(context, storage, account, "Initial1!", true)
                        .code == ResultCode::Success,
                    "cannot prepare initial password");
        }
        const int port = server.bind_to_any_port("127.0.0.1");
        require(port > 0, "cannot bind a test port");
        origin = "http://127.0.0.1:" + std::to_string(port);
        SessionOptions options;
        options.allowed_origin = origin;
        runtime = std::make_unique<SessionRuntime>(context, storage, options);
        bind_session_runtime(*runtime);
        runtime->register_auth_routes(server);
        http::register_student_routes(server);
        worker = std::thread([this] { server.listen_after_bind(); });
        server.wait_until_ready();
        client = std::make_unique<httplib::Client>("127.0.0.1", port);
        client->set_read_timeout(5, 0);
    }

    ~Fixture() {
        server.stop();
        if (worker.joinable()) {
            worker.join();
        }
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    Browser login(const std::string& account, const std::string& password = "Initial1!") {
        const auto result = client->Post(
            "/api/auth/login", {{"Origin", origin}},
            json{{"account_number", account}, {"password", password}}.dump(),
            "application/json");
        expect(result, 200, "Success");
        const auto set_cookie = result->get_header_value("Set-Cookie");
        require(set_cookie.find("team4_session=") != std::string::npos,
                "login did not set the session cookie");
        return {set_cookie.substr(0, set_cookie.find(';')),
                json::parse(result->body).at("data").at("csrf_token")};
    }

    httplib::Result post_enroll(const Browser& browser, const std::string& body) {
        return client->Post("/api/me/enrollments", browser.headers(true), body,
                            "application/json");
    }

    httplib::Result put_password(const Browser& browser, const std::string& body) {
        return client->Put("/api/auth/password", browser.headers(true), body,
                           "application/json");
    }

    fs::path root;
    SystemContext context;
    StorageOptions storage;
    std::string origin;
    std::unique_ptr<SessionRuntime> runtime;
    std::unique_ptr<httplib::Client> client;

private:
    httplib::Server server;
    std::thread worker;
};

bool search_contains_class(const httplib::Result& result, int teaching_class_id) {
    require(bool(result) && result->status == 200, "course search failed");
    // 先把解析结果存下来：直接对 json::parse(...).at("data") 做 range-for，
    // 临时对象在循环开始后可能已经析构，属于悬空引用。
    const json document = json::parse(result->body);
    for (const auto& view : document.at("data")) {
        for (const auto& item : view.at("teaching_classes")) {
            if (item.at("teaching_class_id").get<int>() == teaching_class_id) {
                return true;
            }
        }
    }
    return false;
}

void test_authentication_and_csrf(Fixture& fixture) {
    const auto not_signed_in =
        fixture.client->Get("/api/courses?keyword=SE");
    expect(not_signed_in, 401, "AuthenticationRequired");

    expect(fixture.client->Post("/api/me/enrollments", {},
                                R"({"teaching_class_id":10})",
                                "application/json"),
           401, "AuthenticationRequired");

    auto student = fixture.login("S2023001");
    // 会话有效但缺少 CSRF：写请求必须 403，且不能进入业务代码。
    expect(fixture.client->Post("/api/me/enrollments", student.headers(),
                                R"({"teaching_class_id":10})",
                                "application/json"),
           403, "CsrfRejected");
    expect(fixture.client->Delete("/api/me/enrollments/10", student.headers()),
           403, "CsrfRejected");

    // 教师会话走学生路由：公共业务锁按角色拒绝。
    auto teacher = fixture.login("T2015007");
    expect(fixture.client->Get("/api/courses", teacher.headers()),
           403, "PermissionDenied");
    expect(fixture.client->Get("/api/me/timetable", teacher.headers()),
           403, "PermissionDenied");
}

void test_invalid_json(Fixture& fixture) {
    auto student = fixture.login("S2023001");
    const std::string file_before = read_file(fixture.storage.path);
    const int count_before = fixture.context.enrollment_count(10);

    const std::vector<std::string> invalid_bodies{
        "",
        "{",
        "[]",
        "null",
        "\"teaching_class_id\"",
        R"({"teaching_class_id":10} trailing)",
        R"({"teaching_class_id":10}{"teaching_class_id":11})",
        R"({"teaching_class_id":10,"teaching_class_id":11})",
        R"({"teaching_class_id":10,"extra":1})",
        "{}",
        R"({"other":10})",
        R"({"teaching_class_id":"10"})",
        R"({"teaching_class_id":true})",
        R"({"teaching_class_id":null})",
        R"({"teaching_class_id":10.5})",
        R"({"teaching_class_id":1e2})",
        R"({"teaching_class_id":0})",
        R"({"teaching_class_id":-1})",
        R"({"teaching_class_id":2147483648})",
        R"({"teaching_class_id":999999999999999999999999999999999})",
        R"({"teaching_class_id":10,})",
        std::string(65537, ' '),
    };
    for (const std::string& body : invalid_bodies) {
        expect(fixture.post_enroll(student, body), 400, "InvalidInput");
    }

    // 非法请求都在业务代码之前被拒绝：选课数据、状态文件都不能变化。
    require(fixture.context.enrollment_count(10) == count_before,
            "invalid JSON changed enrollment data");
    require(read_file(fixture.storage.path) == file_before,
            "invalid JSON changed the state file");
}

void test_query_and_path_validation(Fixture& fixture) {
    auto student = fixture.login("S2023001");
    for (const std::string path :
         {"/api/courses?teacher_id=100junk",
          "/api/courses?teacher_id=2147483648",
          "/api/courses?teacher_id=999999999999999999999999",
          "/api/courses?teacher_id=",
          "/api/courses?credits=100junk",
          "/api/courses?credits=-1",
          "/api/courses?credits=2147483648",
          "/api/courses?credits=999999999999999999999999"}) {
        expect(fixture.client->Get(path, student.headers()), 400, "InvalidInput");
    }
    for (const std::string path :
         {"/api/courses/1junk",
          "/api/courses/",
          "/api/courses/0",
          "/api/courses/2147483648",
          "/api/courses/999999999999999999999999",
          "/api/classes/10junk/seats",
          "/api/classes//seats",
          "/api/classes/10.0/seats",
          "/api/classes/0/seats",
          "/api/classes/2147483648/seats"}) {
        expect(fixture.client->Get(path, student.headers()), 400, "InvalidInput");
    }
    expect(fixture.client->Delete("/api/me/enrollments/10junk", student.headers(true)),
           400, "InvalidInput");
    expect(fixture.client->Delete("/api/me/enrollments/", student.headers(true)),
           400, "InvalidInput");
    expect(fixture.client->Delete("/api/me/enrollments/0", student.headers(true)),
           400, "InvalidInput");
    expect(fixture.client->Delete(
               "/api/me/enrollments/999999999999999999999999", student.headers(true)),
           400, "InvalidInput");
    require(fixture.context.enrollment_count(10) == 0,
            "invalid path id changed enrollment data");

    // 合法的完整数字仍应正常工作。
    expect(fixture.client->Get("/api/courses/1", student.headers()),
           200, "Success");
    expect(fixture.client->Get("/api/classes/11/seats", student.headers()),
           200, "Success");
}

void test_enroll_drop_and_inactive_teacher(Fixture& fixture) {
    auto alice = fixture.login("S2023001");
    auto bob = fixture.login("S2023002");

    expect(fixture.post_enroll(alice, R"({"teaching_class_id":10})"),
           200, "Success");
    require(fixture.context.enrollment_count(10) == 1,
            "valid enrollment was not saved");

    const auto timetable = fixture.client->Get("/api/me/timetable", alice.headers());
    expect(timetable, 200, "Success");
    require(json::parse(timetable->body).at("data").size() == 1,
            "timetable did not show the enrollment");
    require(json::parse(timetable->body).at("data")[0].at("teaching_class_id") == 10,
            "timetable returned the wrong class");

    // 管理员停用 class 10 的教师（100）。只改内存，等下一次成功业务操作才保存；
    // 这样能验证失败请求没有写文件。
    require(with_business_lock({900, "A2020001", Role::Administrator},
                               Role::Administrator,
                               [&](LockedServices& services) {
                                   Teacher teacher =
                                       *services.context().find_teacher(100);
                                   teacher.account_active = false;
                                   services.context().apply_teacher_change(teacher);
                               })
                    .code == ResultCode::Success,
            "cannot deactivate the teacher");

    // 可选列表隐藏停用教师的班；其他教师的班仍然出现。
    const auto found = fixture.client->Get("/api/courses?keyword=SE", alice.headers());
    expect(found, 200, "Success");
    const bool offers10 = search_contains_class(found, 10);
    const bool offers11 = search_contains_class(found, 11);
    require(!offers10,
            "inactive teacher's teaching class was still offered: " + found->body);
    require(offers11,
            "active teacher's teaching class disappeared: " + found->body);

    const std::string file_before = read_file(fixture.storage.path);
    const auto rejected = fixture.post_enroll(bob, R"({"teaching_class_id":10})");
    expect(rejected, 400, "InvalidInput");
    const json failure = json::parse(rejected->body);
    require(failure.at("message").get<std::string>().find("inactive") !=
                std::string::npos,
            "inactive teacher error did not explain the reason");
    require(fixture.context.enrollment_count(10) == 1,
            "rejected enrollment of an inactive teacher changed data");
    require(read_file(fixture.storage.path) == file_before,
            "rejected enrollment of an inactive teacher wrote the state file");

    // 停用教师不影响已有选课、历史与课表。
    const auto kept_table = fixture.client->Get("/api/me/timetable", alice.headers());
    expect(kept_table, 200, "Success");
    require(json::parse(kept_table->body).at("data").size() == 1,
            "existing timetable was removed after teacher deactivation");
    const auto kept_mine =
        fixture.client->Get("/api/me/enrollments", alice.headers());
    expect(kept_mine, 200, "Success");
    const json kept_data = json::parse(kept_mine->body).at("data");
    require(kept_data.at("active") == 1,
            "existing enrollment was removed after teacher deactivation");
    // 学分只按 Active 记录累计，上限来自当前规则配置而不是写死。
    require(kept_data.at("credits") == 3,
            "active enrollment credits were not summed from the catalog");
    require(kept_data.at("credit_limit") ==
                fixture.context.rule().maximum_credits,
            "credit limit does not match the configured rule");
    // 换一个上限，接口应返回新配置。
    RegistrationRule custom_rule = fixture.context.rule();
    custom_rule.maximum_credits = 8;
    fixture.context.apply_rule_change(custom_rule);
    const auto custom_limit =
        fixture.client->Get("/api/me/enrollments", alice.headers());
    expect(custom_limit, 200, "Success");
    require(json::parse(custom_limit->body).at("data").at("credit_limit") == 8,
            "custom credit limit was not returned");
    custom_rule.maximum_credits = 18;
    fixture.context.apply_rule_change(custom_rule);

    // 退课不受教师停用影响，退课后保留 Dropped 历史。
    expect(fixture.client->Delete("/api/me/enrollments/10", alice.headers(true)),
           200, "Success");
    require(fixture.context.enrollment_count(10) == 0,
            "drop did not remove the active enrollment");
    const auto after_drop =
        fixture.client->Get("/api/me/enrollments", alice.headers());
    expect(after_drop, 200, "Success");
    require(json::parse(after_drop->body).at("data").at("active") == 0 &&
                json::parse(after_drop->body).at("data").at("dropped") == 1,
            "drop did not keep history as dropped");
    require(json::parse(after_drop->body).at("data").at("credits") == 0,
            "dropped history was counted into active credits");

    // 退课后重新直接提交停用教师的班仍然拒绝。
    expect(fixture.post_enroll(alice, R"({"teaching_class_id":10})"),
           400, "InvalidInput");
}

void test_password_change(Fixture& fixture) {
    auto first = fixture.login("S2023001");
    auto second = fixture.login("S2023001");
    const std::string file_before = read_file(fixture.storage.path);

    const std::vector<std::string> invalid_bodies{
        "{",
        R"({"current_password":"Initial1!","new_password":"Changed1!"} trailing)",
        R"({"current_password":"Initial1!","current_password":"Initial1!","new_password":"Changed1!"})",
        R"({"current_password":"Initial1!","new_password":"Changed1!","extra":1})",
        R"({"current_password":"Initial1!"})",
        R"({"current_password":1,"new_password":"Changed1!"})",
        R"({"current_password":"Initial1!","new_password":1})",
        std::string(65537, ' '),
    };
    for (const std::string& body : invalid_bodies) {
        expect(fixture.put_password(first, body), 400, "InvalidInput");
    }
    // 语义非法：旧密码错误或新密码不符合公共规则。
    for (const std::string body :
         {R"({"current_password":"wrong","new_password":"Changed1!"})",
          R"({"current_password":"Initial1!","new_password":"Abc1!"})",
          R"({"current_password":"Initial1!","new_password":"abcdefg1"})",
          R"({"current_password":"Initial1!","new_password":"ABCDEFG1"})",
          R"({"current_password":"Initial1!","new_password":"Abcdefgh"})",
          R"({"current_password":"Initial1!","new_password":"Abcdef1 "})",
          R"({"current_password":"Initial1!","new_password":"Abcdef1\t"})",
          u8R"({"current_password":"Initial1!","new_password":"Abcdef1中"})"}) {
        expect(fixture.put_password(first, body), 400, "InvalidInput");
    }
    require(read_file(fixture.storage.path) == file_before,
            "rejected password change wrote the state file");
    // 改密失败时两个会话都仍然可用。
    expect(fixture.client->Get("/api/auth/me", first.headers()), 200, "Success");
    expect(fixture.client->Get("/api/auth/me", second.headers()), 200, "Success");

    const auto changed = fixture.put_password(
        first, R"({"current_password":"Initial1!","new_password":"Changed1!"})");
    expect(changed, 200, "Success");
    require(changed->get_header_value("Set-Cookie").find("Max-Age=0") !=
                std::string::npos,
            "successful password change did not clear the cookie");
    // 成功后该账号全部旧会话都被撤销。
    expect(fixture.client->Get("/api/auth/me", first.headers()),
           401, "AuthenticationRequired");
    expect(fixture.client->Get("/api/auth/me", second.headers()),
           401, "AuthenticationRequired");

    // 旧密码不能登录，新密码可以登录（真实 password_hash 校验）。
    expect(fixture.client->Post(
               "/api/auth/login", {{"Origin", fixture.origin}},
               R"({"account_number":"S2023001","password":"Initial1!"})",
               "application/json"),
           401, "AuthenticationRequired");
    fixture.login("S2023001", "Changed1!");
}

}  // namespace

int main() {
    try {
        Fixture fixture;
        test_authentication_and_csrf(fixture);
        test_invalid_json(fixture);
        test_query_and_path_validation(fixture);
        test_enroll_drop_and_inactive_teacher(fixture);
        test_password_change(fixture);
        std::cout << "Student HTTP routes: " << checks << " checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Student HTTP routes FAILED: " << error.what() << "\n";
        return 1;
    }
}
