// 登录页：只调用公共认证接口 POST /api/auth/login。
// 成功后按服务器返回的角色进入学生、教师或管理员页面。
// 登录接口本身不要求 CSRF Token，但服务器会校验 Origin/Referer（同源），
// 所以这里始终用同源 fetch，不手工设置 Origin 头。
(function () {
  "use strict";

  const { api, report } = window.Team4;

  const form = document.getElementById("login-form");
  const errorBox = document.getElementById("login-error");

  function showError(text) {
    errorBox.textContent = text;
  }

  function landingFor(role) {
    if (role === "Administrator") {
      return "/admin.html";
    }
    if (role === "Teacher") {
      return "/teacher.html";
    }
    if (role === "Student") {
      return "/student/index.html";
    }
    return null;
  }

  // 只显示预先定义的提示，不把地址里的任意文本插入页面。
  const notice = new URLSearchParams(window.location.search).get("notice");
  if (notice === "expired") showError("登录已失效，请重新登录。");
  if (notice === "password") showError("密码修改成功，请使用新密码登录。");

  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    showError("");
    const account = document.getElementById("account").value.trim();
    const password = document.getElementById("password").value;
    if (!account || !password) {
      showError("请填写账号和密码");
      return;
    }
    try {
      const payload = await api.post("/api/auth/login", {
        account_number: account,
        password: password,
      });
      const user = (payload && payload.data && payload.data.user) || {};
      const target = landingFor(user.role);
      if (target) {
        window.location.replace(target);
        return;
      }
      showError("账号角色无法识别，请联系管理员。");
    } catch (error) {
      if (error.code === "AuthenticationRequired") {
        showError("账号或密码不正确，或账号已停用");
        return;
      }
      if (error.code === "CsrfRejected") {
        showError("登录来源校验失败：请使用启动说明中指定的完整地址，主机名和端口都要一致。");
        return;
      }
      showError(error.message || "登录失败");
      report(error);
    }
  });
})();
