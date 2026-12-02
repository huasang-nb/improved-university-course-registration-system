'use strict';

let csrfToken = '';
let loggedIn = false;
let sessionExpired = false;

const $ = (id) => document.getElementById(id);

function showMessage(text) {
  $('message').textContent = text;
}

function clearMessage() {
  $('message').textContent = '';
}

async function request(path, options) {
  // 会话已经失效时不再发后续请求，避免刷新其他接口把提示覆盖掉。
  if (sessionExpired && !path.startsWith('/api/auth/login')) {
    throw new Error('登录已失效，请重新登录。');
  }
  const response = await fetch(path, Object.assign({ credentials: 'same-origin' }, options));
  let body = null;
  try {
    body = await response.json();
  } catch (error) {
    body = { code: 'InvalidInput', message: '响应不是 JSON' };
  }
  // 只有“已登录请求收到 401 AuthenticationRequired”才算会话失效；
  // 登录表单的密码错误、403、409、500 都按普通错误处理。
  if (response.status === 401 && body && body.code === 'AuthenticationRequired' &&
      loggedIn && !path.startsWith('/api/auth/login')) {
    handleSessionExpired();
    throw new Error('登录已失效，请重新登录。');
  }
  if (!response.ok || body.code !== 'Success') {
    throw new Error(body.message || ('HTTP ' + response.status));
  }
  return body.data;
}

function handleSessionExpired() {
  sessionExpired = true;
  loggedIn = false;
  showLogin('登录已失效，请重新登录。');
}

function postJson(path, payload) {
  return request(path, {
    method: 'POST',
    headers: {
      'Content-Type': 'application/json',
      'X-CSRF-Token': csrfToken,
    },
    body: JSON.stringify(payload),
  });
}

function putJson(path, payload) {
  return request(path, {
    method: 'PUT',
    headers: {
      'Content-Type': 'application/json',
      'X-CSRF-Token': csrfToken,
    },
    body: JSON.stringify(payload),
  });
}

function deleteWithCsrf(path) {
  return request(path, {
    method: 'DELETE',
    headers: { 'X-CSRF-Token': csrfToken },
  });
}

function line(text, className) {
  const element = document.createElement('div');
  element.textContent = text;
  if (className) {
    element.className = className;
  }
  return element;
}

function formatMinute(totalMinutes) {
  const hours = Math.floor(totalMinutes / 60);
  const minutes = totalMinutes % 60;
  return String(hours).padStart(2, '0') + ':' + String(minutes).padStart(2, '0');
}

function formatMeeting(meeting) {
  return '周' + meeting.day_of_week + ' ' +
    formatMinute(meeting.start_minute) + '-' + formatMinute(meeting.end_minute) +
    ' · ' + meeting.room;
}

function renderCourses(courses) {
  const container = $('courses');
  container.replaceChildren();
  if (courses.length === 0) {
    container.appendChild(line('没有找到匹配课程。', 'empty'));
    return;
  }
  for (const view of courses) {
    const title = view.course.course_code + ' ' + view.course.course_name +
      '（' + view.course.credits + ' 学分）';
    container.appendChild(line(title, 'title'));
    for (const item of view.teaching_classes) {
      const row = document.createElement('div');
      row.className = 'row';
      row.appendChild(line(
        '班 ' + item.teaching_class_id + ' / ' + item.teacher_name +
        ' / 容量 ' + item.capacity + ' / 余 ' + item.remaining_seats,
        'detail'));
      const button = document.createElement('button');
      button.textContent = '选课';
      button.addEventListener('click', () => enroll(item.teaching_class_id));
      row.appendChild(button);
      container.appendChild(row);

      // 上课时间和地点放在可展开区域，列表默认仍然紧凑；余量在选课失败后重查。
      const details = document.createElement('details');
      const summary = document.createElement('summary');
      summary.textContent = '上课时间与地点';
      details.appendChild(summary);
      if (item.meetings.length === 0) {
        details.appendChild(line('未安排上课时间。', 'empty'));
      } else {
        for (const meeting of item.meetings) {
          details.appendChild(line(formatMeeting(meeting), 'detail'));
        }
      }
      container.appendChild(details);
    }
  }
}

function renderTimetable(entries) {
  const container = $('timetable');
  container.replaceChildren();
  if (entries.length === 0) {
    container.appendChild(line('还没有选课。', 'empty'));
    return;
  }
  for (const entry of entries) {
    container.appendChild(line(
      entry.course_code + ' ' + entry.course_name + ' ' +
      entry.teacher_name + ' / ' + formatMeeting(entry.meeting), 'detail'));
  }
}

function renderEnrollments(data) {
  const container = $('enrollments');
  container.replaceChildren();
  container.appendChild(line(
    '有效 ' + data.active + ' 门，已退 ' + data.dropped + ' 门；已选 ' +
    data.credits + ' / ' + data.credit_limit + ' 学分。', 'detail'));
  for (const record of data.records) {
    const row = document.createElement('div');
    row.className = 'row';
    row.appendChild(line(
      '班 ' + record.teaching_class_id + ' / ' + record.status, 'detail'));
    if (record.status === 'active') {
      const button = document.createElement('button');
      button.textContent = '退课';
      button.addEventListener('click', () => drop(record.teaching_class_id));
      row.appendChild(button);
    }
    container.appendChild(row);
  }
}

async function enroll(classId) {
  clearMessage();
  try {
    await postJson('/api/me/enrollments', { teaching_class_id: classId });
    showMessage('选课成功。');
  } catch (error) {
    showMessage('选课失败：' + error.message);
  }
  // 选课成功或失败都按当前关键词重查课程，让余量及时更新；再刷新课表与状态。
  await refreshAll();
  await loadCourses(false);
}

async function drop(classId) {
  clearMessage();
  try {
    await deleteWithCsrf('/api/me/enrollments/' + classId);
    showMessage('退课成功。');
  } catch (error) {
    showMessage('退课失败：' + error.message);
  }
  await refreshAll();
  await loadCourses(false);
}

async function loadCourses(clearFirst) {
  if (clearFirst) {
    clearMessage();
  }
  const keyword = $('keyword').value.trim();
  try {
    const courses = await request('/api/courses?keyword=' + encodeURIComponent(keyword));
    renderCourses(courses);
  } catch (error) {
    renderCourses([]);
    showMessage('查询失败：' + error.message);
  }
}

async function search() {
  await loadCourses(true);
}

async function loadMe() {
  const me = await request('/api/auth/me');
  if (me.user.role !== 'Student') {
    window.location.replace(me.user.role === 'Teacher' ? '/teacher.html' : '/admin.html');
    return false;
  }
  csrfToken = me.csrf_token;
  $('who').textContent = me.user.account_number + '（' + me.user.role + '）';
  loggedIn = true;
  sessionExpired = false;
  $('login-view').classList.add('hidden');
  $('app-view').classList.remove('hidden');
  return true;
}

async function refreshAll() {
  try {
    const timetable = await request('/api/me/timetable');
    renderTimetable(timetable);
    const enrollments = await request('/api/me/enrollments');
    renderEnrollments(enrollments);
  } catch (error) {
    if (sessionExpired) {
      return;
    }
    showMessage('刷新失败：' + error.message);
  }
}

// 手动刷新时也要重新读取课程列表，才能看到其他学生选退课后的最新余量。
// 这里清除旧操作提示；选退课后的自动刷新仍保留刚返回的成功或失败原因。
async function refreshPage() {
  clearMessage();
  await refreshAll();
  if (sessionExpired) {
    return;
  }
  // loadCourses 会使用输入框中的关键词，不会把当前搜索条件清空。
  await loadCourses(false);
}

function showLogin(notice) {
  csrfToken = '';
  loggedIn = false;
  $('app-view').classList.add('hidden');
  $('login-view').classList.remove('hidden');
  $('courses').replaceChildren();
  $('timetable').replaceChildren();
  $('enrollments').replaceChildren();
  clearMessage();
  $('password-message').textContent = '';
  $('login-error').textContent = '';
  $('login-notice').textContent = notice || '';
  // 整合后只使用公共登录入口，避免三个页面各维护一套登录流程。
  const reason = notice && notice.includes('密码修改成功') ? '?notice=password' :
    notice ? '?notice=expired' : '';
  window.location.replace('/login.html' + reason);
}

async function login() {
  $('login-error').textContent = '';
  $('login-notice').textContent = '';
  const account = $('account').value.trim();
  const password = $('password').value;
  if (!account || !password) {
    $('login-error').textContent = '请输入学号和密码。';
    return;
  }
  try {
    await request('/api/auth/login', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ account_number: account, password: password }),
    });
    // 登录接口真正成功后，先解除旧的会话失效标记；否则紧接着的
    // /api/auth/me 会被 request() 的 sessionExpired 守卫直接拒绝，
    // 页面会一直停在“登录已失效”。密码错误时不会走到这里。
    sessionExpired = false;
    $('password').value = '';
    if (!await loadMe()) {
      return;
    }
    await search();
    await refreshAll();
  } catch (error) {
    $('login-error').textContent = '登录失败：' + error.message;
  }
}

async function logout() {
  try {
    await request('/api/auth/logout', {
      method: 'POST',
      headers: { 'X-CSRF-Token': csrfToken },
    });
  } catch (error) {
    // 会话已失效时也回到登录页。
  }
  $('password').value = '';
  showLogin('');
}

// 与服务器 validate_new_password 一致：至少 8 位，只允许 33..126 的可见 ASCII，
// 且必须同时含大写、小写、数字。前端先提示，最终仍以服务器返回为准。
function validateNewPassword(value) {
  if (value.length < 8) {
    return '新密码至少 8 位。';
  }
  let hasUpper = false;
  let hasLower = false;
  let hasDigit = false;
  for (const character of value) {
    const code = character.codePointAt(0);
    if (code < 33 || code > 126) {
      return '新密码只能使用英文大小写字母、数字和英文半角符号，不能有空格、中文或中文标点。';
    }
    if (character >= 'A' && character <= 'Z') hasUpper = true;
    if (character >= 'a' && character <= 'z') hasLower = true;
    if (character >= '0' && character <= '9') hasDigit = true;
  }
  if (!hasUpper || !hasLower || !hasDigit) {
    return '新密码必须同时包含大写字母、小写字母和数字。';
  }
  return '';
}

async function changePassword() {
  $('password-message').textContent = '';
  const currentPassword = $('current-password').value;
  const newPassword = $('new-password').value;
  const confirmation = $('confirm-password').value;
  if (!currentPassword) {
    $('password-message').textContent = '请输入当前密码。';
    return;
  }
  if (!newPassword) {
    $('password-message').textContent = '请输入新密码。';
    return;
  }
  if (!confirmation) {
    $('password-message').textContent = '请再次输入新密码。';
    return;
  }
  if (newPassword !== confirmation) {
    $('password-message').textContent = '两次输入的新密码不一致。';
    return;
  }
  const policyError = validateNewPassword(newPassword);
  if (policyError) {
    $('password-message').textContent = policyError;
    return;
  }
  try {
    await putJson('/api/auth/password', {
      current_password: currentPassword,
      new_password: newPassword,
    });
  } catch (error) {
    $('password-message').textContent = '修改失败：' + error.message;
    return;
  }
  // 服务器成功后已经撤销该账号全部会话并清除 Cookie；不再请求 /api/auth/me
  // 判断结果，直接清空输入、显示提示并回登录页。
  $('current-password').value = '';
  $('new-password').value = '';
  $('confirm-password').value = '';
  $('password-message').textContent = '';
  $('password').value = '';
  showLogin('密码修改成功，请重新登录');
}

$('login-button').addEventListener('click', login);
$('logout-button').addEventListener('click', logout);
$('search-button').addEventListener('click', search);
$('refresh-button').addEventListener('click', refreshPage);
$('change-password-button').addEventListener('click', changePassword);
$('keyword').addEventListener('keydown', (event) => {
  if (event.key === 'Enter') {
    search();
  }
});

// 只读取一次当前身份。其他角色跳转后不再请求学生数据。
loadMe().then(async (isStudent) => {
  if (!isStudent) {
    return;
  }
  await search();
  await refreshAll();
}).catch(() => {
  showLogin('');
});
