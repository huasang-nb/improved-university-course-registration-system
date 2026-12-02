// 这些测试运行实际页面脚本，用简单的页面对象替代浏览器。
// 它们检查角色跳转、退出结果和确认按钮的处理；页面布局仍需要在浏览器里检查。
'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const shared = name => fs.readFileSync(path.join(__dirname, '..', 'shared', name), 'utf8');
let checks = 0;
function check(ok, message) {
  assert.ok(ok, message);
  checks += 1;
}

function element() {
  return {
    value: '', textContent: '', listeners: {}, children: [], style: {},
    addEventListener(name, handler) { this.listeners[name] = handler; },
    appendChild(child) { this.children.push(child); child.parentElement = this; },
    remove() { this.removed = true; },
    focus() { this.focused = true; },
  };
}

async function testLogin() {
  const fields = Object.fromEntries(['login-form', 'login-error', 'account', 'password']
    .map(id => [id, element()]));
  const destinations = [];
  let role = 'Student';
  let failure = null;
  let calls = 0;
  const sandbox = {
    URLSearchParams,
    document: { getElementById: id => fields[id] },
    window: {
      location: { search: '', replace: url => destinations.push(url) },
      Team4: {
        api: { post: async (url, body) => {
          calls += 1;
          check(url === '/api/auth/login', '统一登录调用公共认证接口');
          check(body.account_number === 'S2023001', '账号两端空格被去掉');
          check(body.password === ' Demo2026! ', '登录不擅自修改输入的密码');
          if (failure) throw failure;
          return { data: { user: { role } } };
        } },
        report() {},
      },
    },
  };
  vm.runInNewContext(shared('login.js'), sandbox);
  const submit = () => fields['login-form'].listeners.submit({ preventDefault() {} });
  await submit();
  check(calls === 0, '空账号或密码不会发送请求');
  fields.account.value = ' S2023001 ';
  fields.password.value = ' Demo2026! ';
  for (const [userRole, target] of [
    ['Student', '/student/index.html'], ['Teacher', '/teacher.html'],
    ['Administrator', '/admin.html'],
  ]) {
    role = userRole;
    await submit();
    check(destinations.pop() === target, '登录后跳到对应角色页面：' + role);
  }
  failure = { code: 'AuthenticationRequired' };
  await submit();
  check(destinations.length === 0, '密码错误时不跳转');
  check(fields['login-error'].textContent.includes('账号或密码不正确'), '密码错误有可读提示');
  failure = null;
  role = 'Unknown';
  await submit();
  check(destinations.length === 0, '未知角色不会被当成管理员');
  check(fields['login-error'].textContent.includes('角色无法识别'), '未知角色有可读提示');
}

async function testSharedActions() {
  const passwordButton = element();
  passwordButton.parentElement = element();
  const body = element();
  const keyHandlers = new Map();
  const destinations = [];
  const requests = [];
  let logoutFails = false;
  let modal;
  const document = {
    readyState: 'complete', body, activeElement: passwordButton,
    getElementById: id => id === 'change-password' ? passwordButton : null,
    addEventListener: (name, handler) => keyHandlers.set(name, handler),
    removeEventListener: name => keyHandlers.delete(name),
    createElement(tag) {
      const node = element();
      if (tag === 'div') {
        const controls = Object.fromEntries(['[data-message]', '[data-cancel]', '[data-confirm]', 'input']
          .map(selector => [selector, element()]));
        controls.input.checkValidity = () => /^[1-9][0-9]*$/.test(controls.input.value);
        controls.input.reportValidity = () => { controls.input.invalidReported = true; };
        node.querySelector = selector => {
          if (selector === 'input' && !node.innerHTML.includes('<input')) return null;
          return controls[selector];
        };
        node.controls = controls;
        modal = node;
      }
      return node;
    },
  };
  const sandbox = {
    document, setTimeout() {},
    window: { location: { replace: url => destinations.push(url) } },
    fetch: async (url, options) => {
      requests.push({ url, options });
      const failed = url === '/api/auth/logout' && logoutFails;
      return {
        ok: !failed, status: failed ? 500 : 200,
        json: async () => failed
          ? { code: 'StorageIoError', message: 'save failed' }
          : { data: { user: { role: 'Teacher' }, csrf_token: 'test-token' } },
      };
    },
  };
  vm.runInNewContext(shared('app.js'), sandbox);
  const team4 = sandbox.window.Team4;
  await team4.api.session();
  const logout = passwordButton.parentElement.children[0];
  check(logout.textContent === '退出登录', '教师和管理员顶栏有退出按钮');
  logoutFails = true;
  await logout.listeners.click();
  check(destinations.length === 0, '退出接口失败时不假装已退出');
  logoutFails = false;
  await logout.listeners.click();
  check(requests.at(-1).options.headers['X-CSRF-Token'] === 'test-token', '退出请求带会话 CSRF');
  check(destinations.pop() === '/login.html', '退出成功后回统一登录页');
  team4.report({ code: 'AuthenticationRequired' });
  check(destinations.pop() === '/login.html?notice=expired', '会话失效有明确的重新登录入口');

  let result = team4.actionDialog('删除测试课程？');
  modal.controls['[data-cancel]'].listeners.click();
  check(await result === null, '取消确认框不会执行修改');
  check(modal.removed && !keyHandlers.has('keydown'), '关闭后移除弹窗与键盘监听');
  result = team4.actionDialog('新的容量', 2);
  modal.controls.input.value = '0';
  modal.controls['[data-confirm]'].listeners.click();
  check(!modal.removed && modal.controls.input.invalidReported, '无效容量保持弹窗并提示');
  modal.controls.input.value = '3';
  modal.controls['[data-confirm]'].listeners.click();
  check(await result === '3', '有效容量在确认后交给调用方');
  result = team4.actionDialog('是否关闭本轮选课？');
  keyHandlers.get('keydown')({ key: 'Escape' });
  check(await result === null, 'Escape 取消操作');
}

(async () => {
  await testLogin();
  await testSharedActions();
  console.log('Shared navigation: ' + checks + ' checks passed');
})().catch(error => {
  console.error(error);
  process.exitCode = 1;
});
