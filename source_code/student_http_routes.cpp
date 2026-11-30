// 学生业务路由：课程搜索/详情/名额、课表、我的选课、选课/退课。
//
// 认证、改密和会话统一由公共 SessionRuntime 提供；本文件不保存任何会话、
// 不实现 CSRF，也不直接读写文件。所有业务操作都在公共业务锁内完成，
// 锁内拿到的 context()/service 引用不会带到锁外。
//
// 请求体一律用 nlohmann/json 严格解析：正文超过 64 KiB、不是对象、有重复字段、
// 有未知字段、缺字段或类型不对，都在进入业务代码前返回 400 InvalidInput，
// 因此非法请求不会改动任何选课数据。

#include "student_http_routes.hpp"

#include "session.hpp"
#include "student_query_and_timetable_services.hpp"

#include <charconv>
#include <climits>
#include <initializer_list>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace course_registration {
namespace http {
namespace {

using nlohmann::json;

constexpr std::size_t kMaxBodyBytes = 64u * 1024u;

void invalid_input(httplib::Response& response, const std::string& message) {
    write_result(response, {ResultCode::InvalidInput, message}, ResultSource::Business);
}

// 严格解析正文对象。失败时已经写好 400 响应，调用方直接 return 即可。
bool read_json_object(const httplib::Request& request, httplib::Response& response,
                      json& body,
                      std::initializer_list<const char*> allowed_fields) {
    // 先看长度，避免把超大正文交给解析器；公共认证接口使用同一个上限。
    if (request.body.size() > kMaxBodyBytes) {
        invalid_input(response, "request body exceeds 64 KiB");
        return false;
    }
    bool duplicate_key = false;
    std::set<std::string> keys;
    try {
        // strict=true（默认）要求整个正文被消费完，所以对象后面的 trailing 内容会抛异常。
        body = json::parse(request.body,
                           [&](int, json::parse_event_t event, json& value) {
                               if (event == json::parse_event_t::key) {
                                   const std::string key = value.get<std::string>();
                                   if (!keys.insert(key).second) {
                                       duplicate_key = true;
                                   }
                               }
                               return true;
                           });
    } catch (const std::exception&) {
        invalid_input(response, "request body must be a JSON object");
        return false;
    }
    if (duplicate_key) {
        invalid_input(response, "request body contains duplicate fields");
        return false;
    }
    if (!body.is_object()) {
        invalid_input(response, "request body must be a JSON object");
        return false;
    }
    // 未知字段和缺失字段都在这里拒绝：只允许参数列出的字段，且必须全部出现。
    if (body.size() != allowed_fields.size()) {
        invalid_input(response, "request body contains unknown or missing fields");
        return false;
    }
    for (const char* field : allowed_fields) {
        if (!body.contains(field)) {
            invalid_input(response, "request body contains unknown or missing fields");
            return false;
        }
    }
    return true;
}

// teaching_class_id 必须是正整数，并且能放进 int。JSON 字符串、布尔、小数、
// 0、负数和超过 int 的整数全部拒绝。
bool read_positive_teaching_class_id(const json& body, int& teaching_class_id) {
    const json& value = body["teaching_class_id"];
    if (!value.is_number_integer()) {
        return false;
    }
    if (value.is_number_unsigned()) {
        const unsigned long long number = value.get<unsigned long long>();
        if (number == 0 || number > static_cast<unsigned long long>(INT_MAX)) {
            return false;
        }
        teaching_class_id = static_cast<int>(number);
        return true;
    }
    const long long number = value.get<long long>();
    if (number <= 0 || number > static_cast<long long>(INT_MAX)) {
        return false;
    }
    teaching_class_id = static_cast<int>(number);
    return true;
}

// 查询参数必须整段都是十进制数字；100junk、空串和溢出都拒绝。
// 不使用 std::stoi，避免它只解析前缀而把 100junk 当成 100。
bool parse_non_negative_integer(const std::string& text, int& out) {
    if (text.empty()) {
        return false;
    }
    long long value = 0;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end || value < 0 ||
        value > static_cast<long long>(INT_MAX)) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

bool read_positive_path_id(const std::string& text, int& out) {
    return parse_non_negative_integer(text, out) && out > 0;
}

bool require_student_session(const httplib::Request& request,
                             httplib::Response& response, UserIdentity& actor) {
    const SessionCheck session = require_session(request);
    if (!session.identity) {
        write_result(response, session.result, ResultSource::Session);
        return false;
    }
    actor = *session.identity;
    return true;
}

bool require_write_csrf(const httplib::Request& request,
                        httplib::Response& response) {
    const OperationResult result = require_csrf(request);
    if (result.code != ResultCode::Success) {
        write_result(response, result, ResultSource::Csrf);
        return false;
    }
    return true;
}

json meeting_json(const ClassMeeting& meeting) {
    return json{{"day_of_week", meeting.day_of_week},
                {"start_minute", meeting.start_minute},
                {"end_minute", meeting.end_minute},
                {"room", meeting.room}};
}

json course_view_json(const CourseView& view) {
    json classes = json::array();
    for (const TeachingClassView& item : view.teaching_classes) {
        json meetings = json::array();
        for (const ClassMeeting& meeting : item.meetings) {
            meetings.push_back(meeting_json(meeting));
        }
        classes.push_back(json{{"teaching_class_id", item.teaching_class_id},
                               {"teacher_id", item.teacher_id},
                               {"teacher_name", item.teacher_name},
                               {"capacity", item.capacity},
                               {"active_enrollments", item.active_enrollments},
                               {"remaining_seats", item.remaining_seats},
                               {"meetings", std::move(meetings)}});
    }
    return json{{"course", json{{"course_id", view.course.course_id},
                                {"course_code", view.course.course_code},
                                {"course_name", view.course.course_name},
                                {"credits", view.course.credits}}},
                {"teaching_classes", std::move(classes)}};
}

json seats_json(const SeatsView& view) {
    return json{{"teaching_class_id", view.teaching_class_id},
                {"course_id", view.course_id},
                {"course_code", view.course_code},
                {"course_name", view.course_name},
                {"capacity", view.capacity},
                {"active_enrollments", view.active_enrollments},
                {"remaining_seats", view.remaining_seats}};
}

json timetable_json(const std::vector<TimetableEntry>& entries) {
    json list = json::array();
    for (const TimetableEntry& entry : entries) {
        list.push_back(json{{"teaching_class_id", entry.teaching_class_id},
                            {"course_code", entry.course_code},
                            {"course_name", entry.course_name},
                            {"teacher_name", entry.teacher_name},
                            {"meeting", meeting_json(entry.meeting)}});
    }
    return list;
}

json enrollments_json(const std::vector<Enrollment>& records, int active,
                      int dropped, long long credits, int credit_limit) {
    json list = json::array();
    for (const Enrollment& record : records) {
        list.push_back(json{
            {"teaching_class_id", record.teaching_class_id},
            {"status", record.status == EnrollmentStatus::Active ? "active" : "dropped"}});
    }
    return json{{"active", active}, {"dropped", dropped},
                {"credits", credits}, {"credit_limit", credit_limit},
                {"records", std::move(list)}};
}

}  // namespace

void register_student_routes(httplib::Server& server) {
    server.Get("/api/courses", [](const httplib::Request& request,
                                  httplib::Response& response) {
        UserIdentity actor{};
        if (!require_student_session(request, response, actor)) {
            return;
        }
        CourseSearchFilter filter;
        if (request.has_param("course_code")) {
            filter.course_code = request.get_param_value("course_code");
        }
        if (request.has_param("credits")) {
            int credits = 0;
            if (!parse_non_negative_integer(request.get_param_value("credits"), credits)) {
                invalid_input(response, "credits must be a complete integer in int range");
                return;
            }
            filter.credits = credits;
        }
        if (request.has_param("teacher_id")) {
            int teacher_id = 0;
            if (!parse_non_negative_integer(request.get_param_value("teacher_id"),
                                             teacher_id)) {
                invalid_input(response, "teacher_id must be a complete integer in int range");
                return;
            }
            filter.teacher_id = teacher_id;
        }
        const std::string keyword = request.has_param("keyword")
            ? request.get_param_value("keyword") : std::string();

        OperationResult business{ResultCode::InvalidInput, "query did not run"};
        json data = nullptr;
        const OperationResult checked = with_business_lock(
            actor, Role::Student, [&](LockedServices& services) {
                // 查询对象和 context 引用都只活在这个回调里。
                std::vector<CourseView> courses;
                StudentQueryService query(services.context());
                business = query.search_courses(keyword, filter, courses);
                if (business.code != ResultCode::Success) {
                    return;
                }
                data = json::array();
                for (const CourseView& view : courses) {
                    data.push_back(course_view_json(view));
                }
            });
        if (checked.code != ResultCode::Success) {
            write_result(response, checked, ResultSource::Permission);
            return;
        }
        write_result(response, business, ResultSource::Business, data);
    });

    // 路径编号先按完整字符串取出再解析。空串、100junk、0 和超大数字都返回
    // 400 JSON，不会因 std::stoi 只解析前缀或溢出抛出的异常变成 500/404。
    server.Get(R"(/api/courses/(.*))", [](const httplib::Request& request,
                                          httplib::Response& response) {
        UserIdentity actor{};
        if (!require_student_session(request, response, actor)) {
            return;
        }
        int course_id = 0;
        if (!read_positive_path_id(request.matches[1].str(), course_id)) {
            invalid_input(response, "course id must be a positive integer in int range");
            return;
        }
        OperationResult business{ResultCode::InvalidInput, "query did not run"};
        json data = nullptr;
        const OperationResult checked = with_business_lock(
            actor, Role::Student, [&](LockedServices& services) {
                CourseView view{};
                StudentQueryService query(services.context());
                business = query.course_detail(course_id, view);
                if (business.code == ResultCode::Success) {
                    data = course_view_json(view);
                }
            });
        if (checked.code != ResultCode::Success) {
            write_result(response, checked, ResultSource::Permission);
            return;
        }
        write_result(response, business, ResultSource::Business, data);
    });

    server.Get(R"(/api/classes/(.*)/seats)",
               [](const httplib::Request& request, httplib::Response& response) {
        UserIdentity actor{};
        if (!require_student_session(request, response, actor)) {
            return;
        }
        int teaching_class_id = 0;
        if (!read_positive_path_id(request.matches[1].str(), teaching_class_id)) {
            invalid_input(response,
                          "teaching class id must be a positive integer in int range");
            return;
        }
        OperationResult business{ResultCode::InvalidInput, "query did not run"};
        json data = nullptr;
        const OperationResult checked = with_business_lock(
            actor, Role::Student, [&](LockedServices& services) {
                SeatsView view{};
                StudentQueryService query(services.context());
                business = query.view_available_seats(teaching_class_id, view);
                if (business.code == ResultCode::Success) {
                    data = seats_json(view);
                }
            });
        if (checked.code != ResultCode::Success) {
            write_result(response, checked, ResultSource::Permission);
            return;
        }
        write_result(response, business, ResultSource::Business, data);
    });

    server.Get("/api/me/timetable", [](const httplib::Request& request,
                                       httplib::Response& response) {
        UserIdentity actor{};
        if (!require_student_session(request, response, actor)) {
            return;
        }
        OperationResult business{ResultCode::InvalidInput, "query did not run"};
        json data = nullptr;
        const OperationResult checked = with_business_lock(
            actor, Role::Student, [&](LockedServices& services) {
                std::vector<TimetableEntry> entries;
                StudentQueryService query(services.context());
                business = query.view_timetable(actor, entries);
                if (business.code == ResultCode::Success) {
                    data = timetable_json(entries);
                }
            });
        if (checked.code != ResultCode::Success) {
            write_result(response, checked, ResultSource::Permission);
            return;
        }
        write_result(response, business, ResultSource::Business, data);
    });

    server.Get("/api/me/enrollments", [](const httplib::Request& request,
                                         httplib::Response& response) {
        UserIdentity actor{};
        if (!require_student_session(request, response, actor)) {
            return;
        }
        OperationResult business{ResultCode::InvalidInput, "query did not run"};
        json data = nullptr;
        const OperationResult checked = with_business_lock(
            actor, Role::Student, [&](LockedServices& services) {
                std::vector<Enrollment> records;
                int active = 0;
                int dropped = 0;
                // 学分只累计 Active 记录；上限取当前实际配置，不写死。
                long long credits = 0;
                SystemContext& context = services.context();
                // 只在锁内读取 context，不把引用或迭代器留到锁外。
                for (const Enrollment& record : context.all_enrollments()) {
                    if (record.student_id != actor.user_id) {
                        continue;
                    }
                    records.push_back(record);
                    if (record.status == EnrollmentStatus::Active) {
                        ++active;
                        TeachingClass teaching_class{};
                        if (context.find_teaching_class(
                                record.teaching_class_id, teaching_class)) {
                            Course course{};
                            if (context.find_course(teaching_class.course_id,
                                                    course)) {
                                credits += course.credits;
                            }
                        }
                    } else {
                        ++dropped;
                    }
                }
                business = {ResultCode::Success, "ok"};
                data = enrollments_json(records, active, dropped, credits,
                                        context.rule().maximum_credits);
            });
        if (checked.code != ResultCode::Success) {
            write_result(response, checked, ResultSource::Permission);
            return;
        }
        write_result(response, business, ResultSource::Business, data);
    });

    server.Post("/api/me/enrollments", [](const httplib::Request& request,
                                          httplib::Response& response) {
        UserIdentity actor{};
        if (!require_student_session(request, response, actor)) {
            return;
        }
        if (!require_write_csrf(request, response)) {
            return;
        }
        json body;
        if (!read_json_object(request, response, body, {"teaching_class_id"})) {
            return;
        }
        int teaching_class_id = 0;
        if (!read_positive_teaching_class_id(body, teaching_class_id)) {
            invalid_input(response,
                          "teaching_class_id must be a positive integer in int range");
            return;
        }
        OperationResult business{ResultCode::InvalidInput, "operation did not run"};
        const OperationResult checked = with_business_lock(
            actor, Role::Student, [&](LockedServices& services) {
                business = services.registration_service().enroll(actor,
                                                                  teaching_class_id);
            });
        if (checked.code != ResultCode::Success) {
            write_result(response, checked, ResultSource::Permission);
            return;
        }
        write_result(response, business, ResultSource::Business);
    });

    server.Delete(R"(/api/me/enrollments/(.*))",
                  [](const httplib::Request& request, httplib::Response& response) {
        UserIdentity actor{};
        if (!require_student_session(request, response, actor)) {
            return;
        }
        if (!require_write_csrf(request, response)) {
            return;
        }
        int teaching_class_id = 0;
        if (!read_positive_path_id(request.matches[1].str(), teaching_class_id)) {
            invalid_input(response,
                          "teaching class id must be a positive integer in int range");
            return;
        }
        OperationResult business{ResultCode::InvalidInput, "operation did not run"};
        const OperationResult checked = with_business_lock(
            actor, Role::Student, [&](LockedServices& services) {
                business = services.registration_service().drop(actor,
                                                                teaching_class_id);
            });
        if (checked.code != ResultCode::Success) {
            write_result(response, checked, ResultSource::Permission);
            return;
        }
        write_result(response, business, ResultSource::Business);
    });
}

}  // namespace http
}  // namespace course_registration
