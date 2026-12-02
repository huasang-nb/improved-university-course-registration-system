// 两个页面使用同一个模拟后端，检查另一位学生选课后，刷新按钮能更新余量。
// 运行实际 app.js 和按钮事件；这项测试不代替浏览器布局或真实服务器并发测试。
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const source = fs.readFileSync(process.argv[2] || path.join(__dirname, '../student/app.js'), 'utf8');
let checks = 0;
function check(ok, message) {
  assert.ok(ok, message);
  checks += 1;
}
class Element {
  constructor() {
    this.textContent = '';
    this.value = '';
    this.children = [];
    this.handlers = {};
    this.classList = { add() {}, remove() {} };
  }
  appendChild(child) { this.children.push(child); }
  replaceChildren(...children) { this.children = children; }
  addEventListener(event, handler) { this.handlers[event] = handler; }
}
function text(element) {
  return [element.textContent, ...element.children.map(text)].join(' ');
}
async function page(backend, account) {
  const elements = new Map();
  const get = id => {
    if (!elements.has(id)) elements.set(id, new Element());
    return elements.get(id);
  };
  const calls = [];
  const location = { replace(url) { this.destination = url; } };
  const state = { failCourses: false, expired: false };
  const context = vm.createContext({
    document: { getElementById: get, createElement: () => new Element() },
    window: { location },
    fetch: async (url, options) => {
      const method = options?.method || 'GET';
      calls.push({ url, method });
      let status = 200;
      let code = 'Success';
      let message = '';
      let data = [];
      if (url === '/api/auth/me') {
        data = { user: { account_number: account, role: 'Student' }, csrf_token: 'test-only' };
      } else if (url.startsWith('/api/courses?')) {
        data = [{ course: { course_code: 'SE101', course_name: 'Software Engineering', credits: 3 },
          teaching_classes: [{ teaching_class_id: 10, teacher_name: 'Dr. Wang', capacity: 1,
            remaining_seats: backend.remaining, meetings: [] }] }];
        if (state.failCourses) {
          status = 500; code = 'InternalError'; message = 'test query failure';
        }
      } else if (url === '/api/me/enrollments' && method === 'GET') {
        data = { active: 0, dropped: 0, credits: backend.credits, credit_limit: 18, records: [] };
      } else if (url === '/api/me/enrollments' && method === 'POST') {
        if (account === 'S2023001') {
          backend.remaining = 0;
        } else {
          status = 409; code = 'TimeConflict'; message = 'Time conflict';
        }
      }
      if (state.expired) {
        status = 401; code = 'AuthenticationRequired'; message = 'session expired';
      }
      return { ok: status === 200, status, json: async () => ({ code, message, data }) };
    },
  });
  vm.runInContext(source, context);
  // 等待页面初始化的 Promise 链完成，再通过真正注册的按钮事件进行测试。
  await new Promise(resolve => setImmediate(resolve));
  calls.length = 0;
  return { get, calls, state, context, location, refresh: () => get('refresh-button').handlers.click() };
}
(async () => {
  const backend = { remaining: 1, credits: 4 };
  const alice = await page(backend, 'S2023001');
  const bob = await page(backend, 'S2023002');
  check(text(bob.get('courses')).includes('余 1'), '第二位学生最初看到一个名额');
  await alice.context.enroll(10);
  check(text(bob.get('courses')).includes('余 1'), '其他学生操作后，尚未刷新时保留旧显示');
  bob.get('keyword').value = 'SE101';
  bob.get('message').textContent = '选课失败：Time conflict';
  await bob.refresh();
  check(text(bob.get('courses')).includes('余 0'), '点击刷新后必须显示另一位学生选课后的余量');
  check(bob.calls.some(call => call.url === '/api/courses?keyword=SE101'), '刷新保留搜索条件');
  check(bob.calls.some(call => call.url === '/api/me/timetable'), '刷新仍查询本人课表');
  check(text(bob.get('enrollments')).includes('4 / 18'), '刷新仍显示服务器返回的学分');
  check(bob.get('message').textContent === '', '手动刷新清除上次操作的错误提示');
  check(bob.calls.every(call => call.method === 'GET'), '手动刷新不会替学生发起选退课');

  // 选课失败后也会刷新数据，但不能因此清掉刚收到的失败原因。
  await bob.context.enroll(10);
  check(bob.get('message').textContent.includes('Time conflict'), '选课后的自动刷新保留失败原因');
  backend.remaining = 1;
  await bob.refresh();
  check(text(bob.get('courses')).includes('余 1'), '其他学生退课后手动刷新恢复名额');

  bob.state.failCourses = true;
  await bob.refresh();
  check(bob.get('message').textContent.includes('查询失败'), '查询失败时显示错误，不声称刷新成功');
  check(!text(bob.get('courses')).includes('余 1'), '查询失败时不把旧余量继续当成当前数据');
  bob.state.expired = true;
  bob.calls.length = 0;
  await bob.refresh();
  check(bob.location.destination === '/login.html?notice=expired', '过期会话回登录页');
  check(bob.calls.length === 1, '会话过期后停止后续刷新请求');
  console.log('Student refresh: ' + checks + ' checks passed');
})().catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
