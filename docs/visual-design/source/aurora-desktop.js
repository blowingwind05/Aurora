(() => {
  const root = document.getElementById("aurora-unified");
  const find = (selector) => root.querySelector(selector);
  const collect = (selector) => [...root.querySelectorAll(selector)];

  const scenario = new URLSearchParams(location.search);
  const providerMac = scenario.get("platform") === "macos";
  const scene = providerMac
    ? (scenario.get("scene") === "menu" ? "menu" : "window")
    : (scenario.get("scene") === "tray" ? "tray" : "window");
  const macBuiltInPreview = providerMac && scene === "window";
  const fixedProvider = providerMac && scene === "menu";
  const platformName = providerMac ? "macOS" : "Windows";
  root.dataset.providerPlatform = providerMac ? "macos" : "windows";
  root.dataset.scene = scene;

  const mainWindow = find(".aurora-window");
  mainWindow.setAttribute("aria-label", "Aurora " + platformName + " 主窗口");
  collect(providerMac ? "[data-windows-only]" : "[data-macos-only]").forEach((part) => part.remove());
  if (providerMac) {
    find("[data-window-logo]").replaceWith(document.getElementById("macos-window-logo").content.firstElementChild.cloneNode(true));
    const hostSettings = find("[data-host-settings]");
    const commonSettings = hostSettings.querySelector(".settings");
    commonSettings.setAttribute("data-host-settings", "");
    hostSettings.replaceWith(commonSettings);
    find('[data-session-mode] option[value="fullscreen"]').textContent = "全屏";
    find('[data-session-mode] option[value="borderless"]').textContent = "无边框窗口（推荐）";
    find('[data-window-close-mode] option[value="resident"]').textContent = "隐藏到菜单栏";
    if (macBuiltInPreview) {
      find('[data-provider-mode] option[value="system"]').remove();
      find("[data-provider-fixed]").textContent = "内置 Tailscale";
    }
  }
  if (scene !== "window") {
    collect("[data-window-scene-only]").forEach((part) => part.remove());
    const template = document.getElementById(providerMac ? "macos-menu" : "windows-tray");
    const shell = template.content.cloneNode(true);
    shell.querySelector(providerMac ? ".status-scene" : ".tray-desktop").append(mainWindow);
    root.prepend(shell);
    mainWindow.hidden = scene === "tray";
    root.setAttribute("aria-label", providerMac ? "Aurora macOS 菜单栏预览" : "Aurora Windows 托盘预览");
  }
  document.title = "Aurora " + platformName + ({tray:" 托盘",menu:" 菜单栏"}[scene] ?? "");

  const screens = collect("[data-screen]");
  const nav = collect(".side [data-page], .side [data-nav-more]");
  const refreshNoticeMs = 3000;
  const feedbackTimers = new Map();
  function hideFeedback(region) {
    clearTimeout(feedbackTimers.get(region));
    feedbackTimers.delete(region);
    region.closest(".feedback-slot").classList.remove("is-open");
  }
  function say(page, message, hideAfterMs = 0) {
    const region = find(`[data-feedback="${page}"]`);
    clearTimeout(feedbackTimers.get(region));
    feedbackTimers.delete(region);
    region.lastElementChild.textContent = message;
    region.closest(".feedback-slot").classList.add("is-open");
    if (hideAfterMs > 0) {
      feedbackTimers.set(region, setTimeout(() => hideFeedback(region), hideAfterMs));
    }
  }

  function navigate(page) {
    closeDevicePowerConfirm();
    screens.forEach((screen) => { screen.hidden = screen.dataset.screen !== page; });
    find("[data-provider-demo]").hidden = macBuiltInPreview || page !== "account";
    closeProfileMenu();
    const activeNav = page === "advanced" ? "host" : page;
    const openedFromMore = page === "feedback" || page === "about";
    nav.forEach((button) => {
      const active = button.hasAttribute("data-nav-more") ? openedFromMore : button.dataset.page === activeNav;
      if (active) button.setAttribute("aria-current", "page");
      else button.removeAttribute("aria-current");
    });
    find("[data-confirm]").hidden = true;
    showHostStopConfirm(false);
    showAccountConfirm(false);
    const target = openedFromMore
      ? find(`[data-screen="${page}"] a`)
      : activeNav === page ? find(`.side [data-page="${page}"]`) : find(`[data-screen="${page}"] .back`);
    target.focus({preventScroll:true});
  }

  let openDeviceMenu = null;
  // In-memory design preview. Only simulated on/off and saved flags survive closing.
  const editor = find('.device-password');
  const field = editor.querySelector('input[type=password]');
  const auto = editor.querySelector('.switch');
  const reveal = editor.querySelector('[data-password-eye]');
  const erase = editor.querySelector('[data-password-clear]');
  const save = editor.querySelector('[data-password-save]');
  const demos = new WeakMap();
  let editingCard;
  function openDevicePassword(button) {
    editingCard = button.closest('.device-card');
    const flags = demos.get(editingCard) || { saved: editingCard === find('.device-card'), enabled: false };
    closeDeviceMenu();
    field.placeholder = flags.saved ? '留空保留原密码' : '输入锁屏密码或 PIN';
    auto.checked = flags.enabled;
    erase.hidden = !flags.saved;
    save.disabled = !flags.saved;
    editor.showModal();
    field.focus();
  }
  field.oninput = () => { save.disabled = erase.hidden && !field.value; };
  reveal.onclick = () => {
    const show = field.type === 'password';
    field.type = show ? 'text' : 'password';
    reveal.querySelector('img').src = 'assets/icons/lucide/' + (show ? 'eye-off' : 'eye') + '.svg';
    reveal.setAttribute('aria-label',show ? '隐藏密码' : '显示密码');
  };
  editor.querySelector('[data-password-close]').onclick = () => editor.close();
  editor.onclose = () => {
    field.value = '';
    if (field.type === 'text') reveal.click();
    editingCard = null;
  };
  save.onclick = () => { demos.set(editingCard, {saved:true, enabled:auto.checked}); editor.close(); };
  erase.onclick = () => { demos.set(editingCard, {saved:false, enabled:false}); editor.close(); };

  const devicePowerDialog = find("[data-device-power-confirm]");
  const cancelDevicePower = find("[data-device-power-cancel]");
  const applyDevicePower = find("[data-device-power-apply]");
  let pendingDevicePower = null;

  function openDevicePowerConfirm(command) {
    if (!openDeviceMenu || !connected() || command.getAttribute("aria-disabled") === "true") return;
    const {button: opener} = openDeviceMenu;
    const device = opener.closest(".device-card").dataset.deviceName;
    const shutdown = command.dataset.devicePower === "shutdown";
    const lock = command.dataset.devicePower === "lock";
    const action = lock ? "锁屏" : shutdown ? "关机" : "重启";
    pendingDevicePower = {device, action, opener};
    closeDeviceMenu();
    find("[data-device-power-title]").textContent = shutdown ? "要将「" + device + "」关机吗？" : "要" + action + "「" + device + "」吗？";
    find("[data-device-power-description]").textContent = lock
      ? "远端设备将进入锁屏状态。"
      : shutdown
      ? "关机将断开远程连接。请先保存这台设备上的工作，重新开机后才能连接。"
      : "重启将断开远程连接。请先保存这台设备上的工作。";
    applyDevicePower.textContent = "确认" + action;
    devicePowerDialog.hidden = false;
    accountConfirmBackground.forEach((part) => { part.inert = true; });
    cancelDevicePower.focus({preventScroll:true});
  }

  function closeDevicePowerConfirm(restoreFocus = false) {
    if (!pendingDevicePower) return;
    const {opener} = pendingDevicePower;
    pendingDevicePower = null;
    devicePowerDialog.hidden = true;
    accountConfirmBackground.forEach((part) => { part.inert = false; });
    if (restoreFocus) opener.focus({preventScroll:true});
  }

  devicePowerDialog.addEventListener("keydown", (event) => {
    if (event.key !== "Tab") return;
    event.preventDefault();
    (event.target === cancelDevicePower ? applyDevicePower : cancelDevicePower).focus({preventScroll:true});
  });
  cancelDevicePower.addEventListener("click", () => closeDevicePowerConfirm(true));
  applyDevicePower.addEventListener("click", () => {
    if (!pendingDevicePower) return;
    const {device, action} = pendingDevicePower;
    closeDevicePowerConfirm(true);
    showCenteredNotice("已发送「" + device + "」" + action + "请求 · 预览");
  });

  function showDeviceCopyOptions(visible, moveFocus = true) {
    const {menu} = openDeviceMenu;
    const entry = menu.querySelector("[data-device-copy-open]");
    const panel = menu.querySelector("[data-device-copy-panel]");
    menu.querySelector("[data-device-tools-root]").hidden = visible;
    panel.hidden = !visible;
    entry.setAttribute("aria-expanded", String(visible));
    openDeviceMenu.copyOptions = visible;
    if (moveFocus) (visible ? panel.querySelector("[data-device-copy-back]") : entry).focus({preventScroll:true});
  }

  async function copyDeviceAddress(address) {
    closeDeviceMenu(true);
    try {
      await navigator.clipboard.writeText(address);
      say("device", "已复制 " + address, refreshNoticeMs);
    } catch {
      say("device", "无法复制 · " + address, refreshNoticeMs);
    }
  }

  function closeDeviceMenu(returnFocus = false) {
    if (!openDeviceMenu) return;
    const {button, menu} = openDeviceMenu;
    showDeviceCopyOptions(false, false);
    openDeviceMenu = null;
    menu.hidden = true;
    button.setAttribute("aria-expanded", "false");
    if (returnFocus) button.focus({preventScroll:true});
  }
  root.addEventListener("keydown", (event) => {
    if (openDeviceMenu?.copyOptions && (event.key === "Escape" || event.key === "ArrowLeft")) {
      event.preventDefault();
      showDeviceCopyOptions(false);
      return;
    }
    if (event.key === "Escape") {
      if (pendingDevicePower) {
        event.preventDefault();
        closeDevicePowerConfirm(true);
        return;
      }
      closeDeviceMenu(true);
      if (!hostStopConfirm.hidden) find("[data-host-stop-cancel]").click();
      if (!accountConfirm.hidden) {
        showAccountConfirm(false);
        signOutButton.focus();
      }
    }
  });

  root.addEventListener("keydown", (event) => {
    if (providerMac && event.metaKey && !event.altKey && !event.ctrlKey && event.key === ",") {
      event.preventDefault();
      navigate("settings");
    }
  });

  const state = { left:12, height:52, logo:32, alignment:0, devices:"已发现设备", host:"运行中", network:"已连接", avatar:"照片" };
  const connected = () => !provider.busy && state.network === "已连接";
  const accountStates = {
    "已连接": { detail:"", action:null },
    "未登录": { detail:"登录后可发现同一 Tailscale 网络中的设备。", action:"signin", label:"前往登录" },
    "未安装": providerMac
      ? { detail:"安装 Tailscale 后，即可登录并连接设备。", action:"install", label:"查看安装方式", button:"前往官方下载" }
      : { detail:"启用内置网络服务后，登录同一 Tailscale 账号。", action:"install", label:"查看安装方式", button:"启用 Tailscale" },
    "未启用": { detail:"启用内置网络服务后，登录同一 Tailscale 账号。", action:"install", label:"查看启用方式", button:"启用 Tailscale" },
    "等待批准": { detail:"你的 Tailscale 网络需要管理员批准这台设备。批准后会自动更新。", action:null },
    "已暂停": { detail:"恢复异地连接并保留现有设置。", action:"resume", label:"查看连接状态" },
    "正在启动": { detail:"正在启动 Tailscale，状态会自动刷新。", action:null },
    "状态未知": { detail:"暂时无法读取 Tailscale，请确认后台服务已启动后刷新。", action:null }
  };
  const accountState = () => accountStates[state.network] ?? accountStates["状态未知"];

  const modeSelect = find("[data-provider-mode]");
  const profileTrigger = find("[data-provider-trigger]");
  const profileMenu = find("[data-provider-menu]");
  const profileItems = find("[data-provider-menu-items]");
  const profileRows = [];
  const modePanel = find(".provider-panel");
  const providerDialog = find("[data-provider-confirm]");
  const statusPanel = find("[data-provider-result]");
  const statusText = find("[data-provider-status]");
  const modes = { builtIn:"内置 Tailscale", system:"系统 Tailscale" };
  const systemProfiles = {
    personal:{ name:"林小满", email:"xiaoman.lin@example.com", network:"aurora-demo", address:"100.100.0.18", photo:true, status:"已连接" },
    work:{ name:"周小宁", email:"xiaoning@github", network:"aurora-work", address:"100.100.0.27", photo:false, status:"已连接" },
    studio:{ name:"徐知秋", email:"zhiqiu.xu@example.com", network:"aurora-studio", address:"100.100.0.34", photo:false, status:"未登录" }
  };
  const builtInProfile = { name:"林小满", email:"xiaoman.lin@example.com", network:"aurora-demo", address:"100.100.0.18", photo:true, status:"已连接" };
  const provider = { active:fixedProvider ? "system" : "builtIn", profile:"personal", installed:!macBuiltInPreview, activeSession:false, busy:false, choice:null, retry:null };
  const liveProfile = () => provider.active === "system" ? systemProfiles[provider.profile] : builtInProfile;
  const demoAccount = liveProfile;
  let providerNoticeTimer;

  function renderProvider() {
    modeSelect.hidden = fixedProvider;
    modeSelect.value = provider.active;
    modeSelect.disabled = provider.busy;
    find("[data-provider-fixed]").hidden = !fixedProvider;
    const canChooseProfile = provider.active === "system" && provider.installed;
    profileTrigger.hidden = !canChooseProfile;
    profileTrigger.disabled = provider.busy;
    profileTrigger.setAttribute("aria-label", `切换系统账号，当前显示 ${find("[data-account-name]").textContent}`);
    if (!canChooseProfile || provider.busy) closeProfileMenu();
    for (const row of profileRows) {
      const profile = systemProfiles[row.dataset.providerProfile];
      const active = row.dataset.providerProfile === provider.profile;
      row.setAttribute("aria-checked", String(active));
      row.querySelector("small").textContent = `${profile.email} · ${profile.network}${profile.status === "未登录" ? " · 需重新登录" : ""}`;
      row.lastElementChild.hidden = !active;
    }
    modePanel.setAttribute("aria-busy", String(provider.busy));
    find('[data-result="account"]').disabled = provider.busy;
  }

  function providerNotice(message, {error = false, loading = false, install = false, retry = false, brief = false, scope = "mode"} = {}) {
    clearTimeout(providerNoticeTimer);
    const container = scope === "profile" ? find("[data-provider-profile-feedback]") : modePanel;
    if (statusPanel.parentElement !== container) container.append(statusPanel);
    statusPanel.hidden = !message;
    statusPanel.toggleAttribute("data-error", error);
    statusText.textContent = message;
    find("[data-provider-spinner]").hidden = !loading;
    find("[data-provider-install]").hidden = !install;
    find("[data-provider-retry]").hidden = !retry;
    if (brief) providerNoticeTimer = setTimeout(() => providerNotice(""), 3000);
  }

  function focusProviderField(choice) {
    if (!find('[data-screen="account"]').hidden) choice.field.focus({preventScroll:true});
  }

  function closeProviderConfirm() {
    providerDialog.hidden = true;
    accountConfirmBackground.forEach((part) => { part.inert = false; });
  }

  function chooseProvider(choice) {
    renderProvider();
    if (provider.busy) return;
    providerNotice("");
    if (choice.kind === "mode" && choice.value === "system" && !provider.installed) {
      provider.retry = choice;
      providerNotice("尚未安装系统 Tailscale。内置 Tailscale 仍在使用。", {error:true, install:true});
      return;
    }
    if (choice.kind === "profile" && !provider.activeSession) {
      switchProvider(choice);
      return;
    }
    provider.choice = choice;
    const modeChange = choice.kind === "mode";
    find("[data-provider-confirm-title]").textContent = modeChange ? `要切换到${modes[choice.value]}吗？` : "要切换系统 Tailscale 账号吗？";
    const details = modeChange
      ? `${modes[provider.active]}会停止连接，登录状态会保留。`
      : `系统 Tailscale 会切换到 ${systemProfiles[choice.value].email}，其他已保存账号的登录状态会保留。`;
    find("[data-provider-confirm-body]").textContent = details + (provider.activeSession ? "正在进行的远控会话可能断开。" : "使用 Tailscale 的连接可能暂时中断。");
    accountConfirmBackground.forEach((part) => { part.inert = true; });
    providerDialog.hidden = false;
    find("[data-provider-cancel]").focus({preventScroll:true});
  }

  function switchProvider(choice) {
    const failNext = find("[data-provider-demo-fail]");
    const shouldFail = failNext.checked;
    failNext.checked = false;
    liveProfile().status = state.network;
    provider.busy = true;
    renderOptions();
    providerNotice(choice.kind === "mode" ? `正在切换到${modes[choice.value]}…` : "正在切换系统账号…", {loading:true,scope:choice.kind});
    setTimeout(() => {
      provider.busy = false;
      if (shouldFail) {
        provider.retry = choice;
        renderOptions();
        providerNotice(choice.kind === "mode" ? `切换失败，当前仍使用${modes[provider.active]}。` : "账号切换失败，当前账号保持不变。", {error:true,retry:true,scope:choice.kind});
        if (!find('[data-screen="account"]').hidden) find("[data-provider-retry]").focus({preventScroll:true});
        return;
      }
      if (choice.kind === "mode") provider.active = choice.value;
      else provider.profile = choice.value;
      provider.activeSession = false;
      find("[data-provider-demo-session]").checked = false;
      provider.retry = null;
      state.network = liveProfile().status;
      renderOptions();
      const needsLogin = state.network === "未登录";
      providerNotice(needsLogin ? "此账号需要重新登录。" : "", {scope:choice.kind});
      if (!needsLogin) showCenteredNotice(choice.kind === "mode"
        ? `已切换至${modes[provider.active]}` : `已切换至 ${liveProfile().name}`);
      if (needsLogin && !find('[data-screen="account"]').hidden) find("[data-account-signin]").focus({preventScroll:true});
      else focusProviderField(choice);
    }, 1100);
  }

  function closeProfileMenu(returnFocus = false) {
    if (profileMenu.hidden) return;
    profileMenu.hidden = true;
    profileTrigger.setAttribute("aria-expanded", "false");
    if (returnFocus) profileTrigger.focus({preventScroll:true});
  }

  function openProfileMenu(last = false) {
    if (profileTrigger.hidden || profileTrigger.disabled) return;
    profileMenu.hidden = false;
    profileTrigger.setAttribute("aria-expanded", "true");
    const selected = profileRows.find((row) => row.dataset.providerProfile === provider.profile);
    (last ? profileRows.at(-1) : selected ?? profileRows[0]).focus();
  }

  for (const [key, profile] of Object.entries(systemProfiles)) {
    const row = document.createElement("button");
    row.type = "button";
    row.className = "provider-menu-item";
    row.dataset.providerProfile = key;
    row.setAttribute("role", "menuitemradio");
    row.tabIndex = -1;
    const copy = document.createElement("span");
    const name = document.createElement("strong");
    const detail = document.createElement("small");
    const check = document.createElement("i");
    name.textContent = profile.name;
    check.className = "update-notice-check";
    check.setAttribute("aria-hidden", "true");
    copy.append(name, detail);
    row.append(copy, check);
    profileItems.append(row);
    profileRows.push(row);
    row.addEventListener("click", () => {
      closeProfileMenu(true);
      if (key !== provider.profile) chooseProvider({kind:"profile", value:key, field:profileTrigger});
    });
  }

  profileTrigger.addEventListener("click", () => {
    if (profileMenu.hidden) openProfileMenu();
    else closeProfileMenu(true);
  });
  profileTrigger.addEventListener("keydown", (event) => {
    if (event.key !== "ArrowDown" && event.key !== "ArrowUp") return;
    event.preventDefault();
    openProfileMenu(event.key === "ArrowUp");
  });
  profileMenu.addEventListener("keydown", (event) => {
    if (event.key === "Escape") {
      event.preventDefault();
      event.stopPropagation();
      closeProfileMenu(true);
      return;
    }
    if (event.key === "Tab") {
      closeProfileMenu(true);
      return;
    }
    const index = profileRows.indexOf(event.target);
    const length = profileRows.length;
    const next = {ArrowDown:(index + 1) % length, ArrowUp:(index - 1 + length) % length, Home:0, End:length - 1}[event.key];
    if (next !== undefined) {
      event.preventDefault();
      profileRows[next].focus();
    }
  });
  root.ownerDocument.addEventListener("pointerdown", ({target}) => {
    if (!profileMenu.hidden && !profileMenu.contains(target) && !profileTrigger.contains(target)) closeProfileMenu();
  });
  modeSelect.addEventListener("change", () => {
    if (modeSelect.value !== provider.active) chooseProvider({kind:"mode", value:modeSelect.value, field:modeSelect});
  });
  find("[data-provider-cancel]").addEventListener("click", () => {
    closeProviderConfirm();
    focusProviderField(provider.choice);
  });
  find("[data-provider-apply]").addEventListener("click", () => {
    closeProviderConfirm();
    switchProvider(provider.choice);
  });
  providerDialog.addEventListener("keydown", (event) => {
    if (event.key === "Escape") {
      event.preventDefault();
      event.stopPropagation();
      find("[data-provider-cancel]").click();
    }
    if (event.key === "Tab") {
      event.preventDefault();
      find(event.target.matches("[data-provider-cancel]") ? "[data-provider-apply]" : "[data-provider-cancel]").focus();
    }
  });
  find("[data-provider-retry]").addEventListener("click", () => chooseProvider(provider.retry));
  find("[data-provider-install]").addEventListener("click", () => {
    provider.installed = true;
    find("[data-provider-demo-installed]").checked = true;
    providerNotice("系统 Tailscale 已安装。请重新选择运行方式。", {brief:true});
    modeSelect.focus({preventScroll:true});
  });
  find("[data-provider-demo-installed]").addEventListener("change", ({target}) => {
    provider.installed = target.checked;
    if (provider.active === "system") state.network = provider.installed ? liveProfile().status : "未安装";
    providerNotice("");
    renderOptions();
  });
  find("[data-provider-demo-session]").addEventListener("change", ({target}) => { provider.activeSession = target.checked; });

  const accountNav = find(".account-nav");
  const accountConfirm = find("[data-account-confirm]");
  const accountConfirmBackground = collect(".aurora-window > :is(.titlebar,.shell,.project-session)");
  const signOutButton = find("[data-account-signout]");
  const avatarPhotos = collect("[data-account-photo]");
  const avatarInitials = collect("[data-account-initial]");
  const avatarMarks = collect("[data-account-mark]");
  avatarPhotos.forEach((image) => image.addEventListener("error", () => {
    state.avatar = "首字";
    renderAccount();
  }));

  function showAccountConfirm(open) {
    accountConfirm.hidden = !open;
    accountConfirmBackground.forEach((part) => { part.inert = open; });
    if (open) find("[data-account-cancel]").focus({preventScroll:true});
  }
  accountConfirm.addEventListener("keydown", (event) => {
    if (event.key !== "Tab") return;
    event.preventDefault();
    const next = event.target.matches("[data-account-cancel]") ? "[data-account-logout]" : "[data-account-cancel]";
    find(next).focus({preventScroll:true});
  });
  function renderAccount() {
    const signedIn = connected();
    const presentation = state.network === "未安装" && provider.active === "system"
      ? {detail:"安装系统 Tailscale 后即可登录。",action:"install",button:"安装 Tailscale"}
      : accountState();
    const label = provider.busy ? "正在切换" : state.network;
    const loginName = demoAccount().email?.trim() || "";
    const accountName = demoAccount().name?.trim() || loginName;
    const hasIdentity = Boolean(accountName) && (signedIn || provider.busy && state.network === "已连接");
    const hasPhoto = hasIdentity && demoAccount().photo && state.avatar === "照片" && avatarPhotos[0].hasAttribute("src");
    avatarPhotos.forEach((image) => { image.hidden = !hasPhoto; });
    avatarInitials.forEach((initial) => {
      initial.textContent = Array.from(accountName)[0] || "T";
      initial.hidden = !hasIdentity || hasPhoto;
    });
    avatarMarks.forEach((mark) => { mark.hidden = hasIdentity; });
    const name = hasIdentity ? accountName : "Tailscale";
    const navName = signedIn ? accountName || demoAccount().network?.trim() || "Tailscale" : "Tailscale";
    const navDetail = signedIn ? (/^[^@]+@github$/i.test(loginName) ? "GitHub" : "Tailscale") : label;
    find("[data-account-nav-name]").textContent = navName;
    find("[data-account-nav-status]").textContent = navDetail;
    accountNav.setAttribute("aria-label", [navName, navDetail].join("，"));
    accountNav.dataset.tooltip = [navName, navDetail].join(" · ");

    find("[data-account-name]").textContent = name;
    find("[data-account-email]").textContent = demoAccount().email;
    find("[data-account-email]").hidden = !hasIdentity;
    find("[data-account-network]").textContent = demoAccount().network;
    find("[data-provider-address]").textContent = demoAccount().address;
    find("[data-account-details]").hidden = !signedIn;
    const status = find("[data-account-status]");
    status.classList.toggle("ready", signedIn);
    status.classList.toggle("account-pending", ["未登录","等待批准","正在启动"].includes(label));
    status.lastElementChild.textContent = label;
    signOutButton.hidden = !signedIn;
    for (const action of ["signin","install","resume"]) {
      find(`[data-account-${action}]`).hidden = provider.busy || presentation.action !== action;
    }
    if (presentation.button) find("[data-account-install]").textContent = presentation.button;
    const detail = find("[data-account-signin-detail]");
    detail.hidden = signedIn || provider.busy;
    detail.textContent = presentation.detail;
    renderProvider();
    if (!signedIn && providerDialog.hidden) showAccountConfirm(false);
  }
  const messages = {
    installHost: ["host", "实际启用需确认安装 Sunshine · 预览"],
    restart: ["host", "Sunshine 已重新启动 · 预览"]
  };

  function renderOptions() {
    root.style.setProperty("--brand-x", `${state.left}px`);
    root.style.setProperty("--title-height", `${state.height}px`);
    root.style.setProperty("--logo-size", `${state.logo}px`);
    root.style.setProperty("--han-shift", `${state.alignment}px`);
    const ready = connected();
    const presentation = accountState();
    const empty = state.devices === "未发现设备";
    find("[data-empty]").hidden = !ready || !empty;
    find(".device-list").hidden = !ready || empty;
    find('[data-result="device"]').hidden = !ready;
    collect("[data-tailnet-only]").forEach((item) => {
      item.hidden = !ready;
    });
    if (empty || !ready) {
      closeDeviceMenu();
      closeDevicePowerConfirm();
    }
    find("[data-device-signin]").hidden = ready;
    find("[data-device-signin-detail]").textContent = state.network === "未登录"
      ? "登录 Tailscale 验证身份，即可连接局域网和异地设备。"
      : presentation.detail;
    find("#aurora-device-signin-title").textContent = state.network === "未登录"
      ? "登录后连接设备"
      : "连接 Tailscale 后使用设备";
    const signInLabel = presentation.label ?? "查看 Tailscale 状态";
    find("[data-device-signin-action]").textContent = signInLabel;
    find("[data-device-signin-action]").hidden = provider.busy;
    if (provider.busy) {
      find("#aurora-device-signin-title").textContent = "正在切换 Tailscale";
      find("[data-device-signin-detail]").textContent = "切换完成后将重新查找设备。";
    }
    const hostReady = state.host === "运行中";
    find("[data-host-addresses]").hidden = !hostReady;
    renderProjectHost();
    const managedHost = projectHost.mode === "managed";
    find("[data-host-setup]").hidden = managedHost || hostReady;
    find("[data-host-allow-row]").hidden = !managedHost;
    hostAllowed.checked = hostReady;
    if (!managedHost || !hostReady) showHostStopConfirm(false);
    find("[data-host-tag]").classList.toggle("ready", hostReady);
    find("[data-host-tag]").lastElementChild.textContent = state.host;
    if (!hostReady) find("[data-confirm]").hidden = true;
    if (!hostReady) hideFeedback(find('[data-feedback="host"]'));
    renderAccount();
  }
  function demoSignIn(page, nextFocus) {
    liveProfile().status = "已连接";
    state.network = "已连接";
    renderOptions();
    nextFocus.focus({preventScroll:true});
    say(page, "已登录 Tailscale · 预览", refreshNoticeMs);
  }

  const categoryButtons = collect("[data-category]");
  const optionRows = collect("[data-option]");
  const search = find("[data-setting-search]");
  function filterOptions() {
    const term = search.value.trim().toLowerCase();
    const category = find('[data-category][aria-pressed="true"]').dataset.category;
    for (const row of optionRows) {
      row.hidden = term ? !`${row.firstElementChild.textContent} ${row.dataset.key}`.toLowerCase().includes(term) : row.dataset.option !== category;
    }
    find("[data-no-matches]").hidden = optionRows.some((row) => !row.hidden);
  }
  search.addEventListener("input", filterOptions);
  const streamTabs = collect('.stream-tabs [role="tab"]');
  const streamPanels = streamTabs.map((tab) => document.getElementById(tab.getAttribute("aria-controls")));

  function activateStreamTab(index) {
    streamTabs.forEach((tab, position) => {
      const selected = position === index;
      tab.setAttribute("aria-selected", String(selected));
      tab.tabIndex = selected ? 0 : -1;
      streamPanels[position].hidden = !selected;
    });
  }

  streamTabs.forEach((tab, index) => {
    tab.addEventListener("click", () => activateStreamTab(index));
    tab.addEventListener("keydown", (event) => {
      const last = streamTabs.length - 1;
      let next;
      switch (event.key) {
        case "ArrowLeft": next = index === 0 ? last : index - 1; break;
        case "ArrowRight": next = index === last ? 0 : index + 1; break;
        case "Home": next = 0; break;
        case "End": next = last; break;
        default: return;
      }
      event.preventDefault();
      activateStreamTab(next);
      streamTabs[next].focus({preventScroll:true});
    });
  });

  const bitrate = find("#aurora-unified-bitrate");
  const bitrateValue = find(".bitrate-control output");
  bitrate.addEventListener("input", () => {
    const value = `${bitrate.value} Mbps`;
    bitrateValue.value = value;
    bitrate.setAttribute("aria-valuetext", value);
  });
  const vsync = find("[data-vsync]");
  const framePacing = find("[data-frame-pacing]");
  vsync.addEventListener("change", () => {
    framePacing.disabled = !vsync.checked;
    if (!vsync.checked) framePacing.checked = false;
  });
  const shortcuts = find("#aurora-stream-shortcuts");
  const shortcutScope = find("[data-shortcut-scope]");
  shortcuts.addEventListener("change", () => { shortcutScope.disabled = !shortcuts.checked; });

  const hdr = find("[data-stream-hdr]");
  const decoder = find("[data-stream-decoder]");
  let decoderBeforeHdr = decoder.value;
  hdr.addEventListener("change", () => {
    if (hdr.checked) decoderBeforeHdr = decoder.value;
    decoder.value = hdr.checked ? "auto" : decoderBeforeHdr;
    decoder.disabled = hdr.checked;
  });

  const refreshActions = {
    device: {
      label: "正在刷新设备列表",
      result: () => connected() ? ["设备列表已刷新 · 预览", refreshNoticeMs] : null
    },
    host: {
      label: "正在检测本机被控",
      result: () => [`检测完成。被控服务${state.host} · 预览`, state.host === "运行中" ? refreshNoticeMs : 0]
    },
    account: {
      label: "正在刷新 Tailscale 状态",
      result: () => [`刷新完成。${state.network} · 预览`, connected() ? refreshNoticeMs : 0]
    }
  };

  function runPreviewRefresh(button, page, action) {
    const label = button.getAttribute("aria-label");
    const tooltip = button.dataset.tooltip;
    hideFeedback(find(`[data-feedback="${page}"]`));
    button.setAttribute("data-refreshing", "");
    button.setAttribute("aria-busy", "true");
    button.setAttribute("aria-disabled", "true");
    button.setAttribute("aria-label", action.label);
    button.dataset.tooltip = action.label;

    // Illustrate the pending state before delivering the simulated result.
    setTimeout(() => {
      button.removeAttribute("data-refreshing");
      button.removeAttribute("aria-busy");
      button.removeAttribute("aria-disabled");
      button.setAttribute("aria-label", label);
      button.dataset.tooltip = tooltip;
      const result = action.result();
      if (result) say(page, ...result);
    }, 700);
  }

  const projectWindow = find(".aurora-window");
  const session = find(".project-session");
  const sessionPicture = find("[data-session-picture]");
  const sessionState = find("[data-session-status]");
  const fullSession = find("[data-session-fullscreen]");
  const sessionStats = find("[data-session-stats]");
  let sessionOrigin;
  let sessionTimer;

  function displaySessionFullscreen(enabled) {
    session.toggleAttribute("data-fullscreen", enabled);
    fullSession.textContent = enabled ? "退出全屏" : "全屏";
    fullSession.setAttribute("aria-pressed", String(enabled));
  }

  function openProjectSession(trigger, card) {
    clearTimeout(sessionTimer);
    sessionOrigin = trigger;
    find("[data-session-device]").textContent = card.dataset.deviceName;
    const wallpaper = card.querySelector(".device-cover");
    const wallpaperStyle = getComputedStyle(wallpaper, "::after");
    sessionPicture.style.setProperty("--session-picture", wallpaperStyle.backgroundImage);
    sessionPicture.style.setProperty("--session-picture-position", wallpaperStyle.backgroundPosition);
    sessionState.textContent = "正在连接…";
    sessionPicture.hidden = true;
    find("[data-session-metrics]").hidden = true;
    sessionStats?.setAttribute("aria-pressed", "false");
    displaySessionFullscreen(find("[data-session-mode]").value === "fullscreen");
    session.hidden = false;
    fullSession.focus({preventScroll:true});
    sessionTimer = setTimeout(() => {
      sessionPicture.hidden = false;
      sessionState.textContent = "已连接";
    }, 550);
  }

  function closeProjectSession() {
    if (session.hidden || session.hasAttribute("data-closing")) return;
    clearTimeout(sessionTimer);
    session.setAttribute("data-closing", "");
    sessionState.textContent = "正在断开…";
    sessionTimer = setTimeout(() => {
      session.hidden = true;
      session.removeAttribute("data-closing");
      sessionOrigin?.focus({preventScroll:true});
    }, 260);
  }

  fullSession.addEventListener("click", () => displaySessionFullscreen(!session.hasAttribute("data-fullscreen")));
  collect("[data-session-disconnect]").forEach((button) => button.addEventListener("click", closeProjectSession));
  sessionStats?.addEventListener("click", () => {
    const metrics = find("[data-session-metrics]");
    metrics.hidden = !metrics.hidden;
    sessionStats.setAttribute("aria-pressed", String(!metrics.hidden));
  });
  session.addEventListener("keydown", (event) => {
    if (event.key === "Escape" && session.hasAttribute("data-fullscreen")) {
      displaySessionFullscreen(false);
      event.stopPropagation();
    }
  });

  const wakePanel = find("[data-window-reopen]");
  function hideProjectWindow(isQuit) {
    if (!session.hidden && isQuit) {
      clearTimeout(sessionTimer);
      session.hidden = true;
      session.removeAttribute("data-closing");
    }
    projectWindow.hidden = true;
    const taskbar = find(".tray-trigger") || find(".status-toggle");
    if (taskbar && !isQuit) taskbar.focus({preventScroll:true});
    else {
      find("[data-window-message]").hidden = !isQuit;
      wakePanel.hidden = false;
      find("[data-window-restore]").focus({preventScroll:true});
    }
  }
  find("[data-window-close]").addEventListener("click", () => {
    hideProjectWindow(find("[data-window-close-mode]").value === "exit");
  });
  find("[data-window-minimize]").addEventListener("click", () => hideProjectWindow(false));
  find("[data-window-maximize]").addEventListener("click", (event) => {
    const enlarged = projectWindow.dataset.windowSize !== "maximized";
    projectWindow.dataset.windowSize = enlarged ? "maximized" : "normal";
    event.currentTarget.setAttribute("aria-label", enlarged ? "还原" : (providerMac ? "缩放" : "最大化"));
  });
  find("[data-window-restore]").addEventListener("click", () => {
    wakePanel.hidden = true;
    projectWindow.hidden = false;
    find(".side [aria-current=page]").focus({preventScroll:true});
  });

  const moreTrigger = find("[data-nav-more]");
  const morePanel = find("[data-nav-more-panel]");
  function showProjectMore(open, returnFocus = false) {
    morePanel.hidden = !open;
    moreTrigger.setAttribute("aria-expanded", String(open));
    if (returnFocus) moreTrigger.focus({preventScroll:true});
  }
  moreTrigger.addEventListener("click", () => showProjectMore(morePanel.hidden));
  collect("[data-more-page]").forEach((button) => button.addEventListener("click", () => {
    showProjectMore(false);
    navigate(button.dataset.morePage);
  }));
  moreTrigger.addEventListener("keydown", (event) => {
    if (event.key === "ArrowUp" || event.key === "ArrowDown") {
      event.preventDefault();
      showProjectMore(true);
      morePanel.querySelector("button").focus({preventScroll:true});
    }
  });
  root.ownerDocument.addEventListener("pointerdown", (event) => {
    if (!morePanel.hidden && !event.target.closest(".nav-more")) showProjectMore(false);
  });
  root.ownerDocument.addEventListener("keydown", (event) => {
    if (!morePanel.hidden && event.key === "Escape") showProjectMore(false, true);
  });
document.querySelector('[data-export-logs]').addEventListener('click', () => {
  showProjectMore(false, true);
  openExportPreview();
});
  const updateButton = find("[data-project-updates]");
  const updateNotice = find("[data-update-notice]");
  let updateNoticeTimer;
  function showCenteredNotice(text) {
    clearTimeout(updateNoticeTimer);
    find("[data-project-updates-status]").textContent = text;
    updateNotice.setAttribute("data-visible", "");
    updateNoticeTimer = setTimeout(() => updateNotice.removeAttribute("data-visible"), 3000);
  }
  // Local preview only. Both entry points share one simulated update.
  const release = find("[data-release]");
  const details = find(".release-dialog");
  const ring = release.querySelector(".release-progress");
  const updateLabel = find("[data-update-label]");
  let phase = scenario.get("update") === "current" ? "current" : "available";
  release.hidden = phase === "current" || scenario.get("update") === "manual";
  function setReleaseLabel(label) {
    release.dataset.tooltip = label;
    release.setAttribute("aria-label", label);
  }
  function centerDetails() {
    if (!details.open) return;
    const bounds = projectWindow.getBoundingClientRect();
    const y = bounds.top + (bounds.height - details.offsetHeight) / 2;
    details.style.top = Math.max(12, Math.min(y, innerHeight - details.offsetHeight - 12)) + "px";
  }
  window.addEventListener("resize", centerDetails);
  function installWhenIdle() {
    if (!session.hidden) {
      phase = "waiting";
      setReleaseLabel("远控结束后自动更新");
      return;
    }
    phase = "installing";
    setReleaseLabel("正在安装并重启…");
    showCenteredNotice("正在安装并重启…");
    setTimeout(() => {
      phase = "current";
      release.hidden = true;
      release.removeAttribute("aria-busy");
      release.removeAttribute("aria-disabled");
      find(".about-version").textContent = "版本 0.9.0";
      showCenteredNotice("已更新至 0.9.0");
    }, 1400);
  }
  new MutationObserver(() => {
    if (phase === "waiting" && session.hidden) installWhenIdle();
  }).observe(session, { attributes:true, attributeFilter:["hidden"] });
  function startUpdate() {
    if (phase !== "available") return;
    if (details.open) details.close();
    phase = "downloading";
    release.hidden = false;
    release.setAttribute("aria-busy", "true");
    release.setAttribute("aria-disabled", "true");
    let progress = 0;
    setReleaseLabel("正在下载 0.9.0");
    const timer = setInterval(() => {
      progress += 1;
      ring.style.strokeDasharray = progress + " 100";
      release.setAttribute("aria-label", "正在下载 " + progress + "%");
      if (progress === 100) {
        clearInterval(timer);
        installWhenIdle();
      }
    }, 45);
  }
  function showReleaseDetails() {
    if (phase !== "available" || details.open) return;
    release.hidden = false;
    find("[data-release-now]").textContent = session.hidden
      ? "更新并重启" : "远控结束后更新并重启";
    details.showModal();
    centerDetails();
  }
  release.addEventListener("click", showReleaseDetails);
  find("[data-release-later]").addEventListener("click", () => details.close());
  find("[data-release-now]").addEventListener("click", startUpdate);
  updateButton.addEventListener("click", () => {
    if (updateButton.hasAttribute("aria-busy")) return;
    clearTimeout(updateNoticeTimer);
    updateNotice.removeAttribute("data-visible");
    updateButton.setAttribute("aria-busy", "true");
    updateButton.setAttribute("aria-disabled", "true");
    updateLabel.textContent = "正在检查…";
    setTimeout(() => {
      updateLabel.textContent = "检查更新";
      updateButton.removeAttribute("aria-busy");
      updateButton.removeAttribute("aria-disabled");
      showProjectMore(false, morePanel.contains(root.ownerDocument.activeElement));
      if (phase === "available") {
        showReleaseDetails();
      } else {
        showCenteredNotice(phase === "current" ? "当前已是最新版本" : release.dataset.tooltip);
      }
    }, 550);
  });

  const topBarSetting = find("[data-fullscreen-top-bar]");
  if (topBarSetting) {
    fullScreenTopBarPreference.subscribe(enabled => { topBarSetting.checked = enabled; });
    topBarSetting.addEventListener("change", () => fullScreenTopBarPreference.set(topBarSetting.checked));
  }

  find("[data-reset-settings]").addEventListener("click", () => {
    for (const control of collect('[data-screen="settings"] :is(input,select)')) {
      if (control instanceof HTMLSelectElement) {
        control.selectedIndex = Math.max(0, [...control.options].findIndex((option) => option.defaultSelected));
      } else if (control.type === "checkbox") control.checked = control.defaultChecked;
      else control.value = control.defaultValue;
    }
    if (topBarSetting) fullScreenTopBarPreference.set(topBarSetting.checked);
    bitrate.dispatchEvent(new Event("input"));
    framePacing.disabled = !vsync.checked;
    shortcutScope.disabled = !shortcuts.checked;
    decoder.disabled = hdr.checked;
    decoderBeforeHdr = decoder.value;
    const feedback = find("[data-settings-reset-notice]");
    clearTimeout(feedbackTimers.get(feedback));
    feedback.textContent = "已恢复默认设置";
    feedbackTimers.set(feedback, setTimeout(() => { feedback.textContent = ""; }, refreshNoticeMs));
  });

  const hostSetupPanel = find("[data-project-host-setup]");
  const hostDetailsPanel = find("[data-host-settings]");
  const hostUtilities = find("[data-project-host-links]");
  const projectHost = {mode:"managed", access:"ready"};
  let rememberedHostLogin = false;
  function renderProjectHost() {
    const running = state.host === "运行中";
    const managed = projectHost.mode === "managed";
    const access = managed && projectHost.access !== "permission" ? "ready" : projectHost.access;
    find("[data-open-host-original]").hidden = managed;
    hostSetupPanel.hidden = !running || access === "ready";
    hostDetailsPanel.hidden = !running || access !== "ready";
    hostUtilities.hidden = managed || !running || access !== "ready";
    const form = find("[data-project-host-form]");
    const setup = access === "create";
    form.hidden = !setup && access !== "login";
    const confirmation = form.querySelector('[name="confirm"]');
    confirmation.parentElement.hidden = !setup;
    confirmation.required = setup;
    find("[data-project-host-title]").textContent = setup ? "创建管理账号" : "登录 Sunshine";
    find("[data-project-host-submit]").textContent = setup ? "创建并登录" : "登录";
    const permission = find("[data-project-host-permission]");
    const certificate = find("[data-project-host-certificate]");
    if (permission) permission.hidden = access !== "permission";
    if (certificate) certificate.hidden = access !== "certificate";
    const forget = find("[data-forget-host]");
    if (forget) {
      const showSavedLogin = !managed && rememberedHostLogin;
      forget.hidden = !showSavedLogin;
      find("[data-host-login-note]").textContent = showSavedLogin ? "已登录 · 凭据保存在 Windows 凭据管理器" : "";
      find("[data-host-login-note]").hidden = !showSavedLogin;
    }
  }
  function finishProjectHostSetup() {
    projectHost.access = "ready";
    renderProjectHost();
    find('[data-screen="host"] [data-page="advanced"]').focus({preventScroll:true});
  }

  find('[data-result="installHost"]').addEventListener("click", (event) => {
    event.stopPropagation();
    state.host = "运行中";
    projectHost.access = providerMac ? "permission" : (projectHost.mode === "managed" ? "ready" : "create");
    renderOptions();
    const start = hostDetailsPanel.hidden
      ? collect("[data-project-host-setup] :is(input,button)").find((part) => !part.closest("[hidden]"))
      : hostDetailsPanel.querySelector('[data-page="advanced"]');
    start?.focus({preventScroll:true});
  });
  const hostForm = find("[data-project-host-form]");
  function submitProjectHostForm() {
    const fields = [...hostForm.querySelectorAll('input:not([type="checkbox"])')];
    const invalid = fields.find((field) => !field.closest("[hidden]") && !field.validity.valid);
    if (invalid) {
      invalid.reportValidity();
      return;
    }
    const [username, password, confirmation] = fields;
    const problem = find("[data-host-login-error]");
    if (projectHost.access === "create" && confirmation.value !== password.value) {
      problem.hidden = false;
      confirmation.focus();
      return;
    }
    problem.hidden = true;
    const remember = hostForm.querySelector('[name="remember"]');
    rememberedHostLogin = Boolean(remember?.checked);
    username.value = password.value = confirmation.value = "";
    if (remember) remember.checked = false;
    finishProjectHostSetup();
  }
  find("[data-project-host-submit]").addEventListener("click", submitProjectHostForm);
  hostForm.addEventListener("keydown", (event) => {
    if (event.key === "Enter" && event.target.matches('input:not([type="checkbox"])')) {
      event.preventDefault();
      submitProjectHostForm();
    }
  });
  find("[data-project-host-continue]")?.addEventListener("click", () => {
    if (projectHost.mode === "managed") {
      finishProjectHostSetup();
      return;
    }
    projectHost.access = "create";
    renderProjectHost();
    find("[data-project-host-form] input").focus({preventScroll:true});
  });
  find("[data-project-host-import]")?.addEventListener("click", () => {
    projectHost.access = "login";
    renderProjectHost();
    find("[data-project-host-form] input").focus({preventScroll:true});
  });
  collect("[data-project-host-privacy]").forEach((button) => {
    button.addEventListener("click", () => say("host", "已打开 macOS 隐私设置 · 预览", refreshNoticeMs));
  });
  find("[data-open-host-original]").addEventListener("click", () => say("host", "已打开 Sunshine 原版设置 · 预览", refreshNoticeMs));
  find("[data-forget-host]")?.addEventListener("click", () => {
    rememberedHostLogin = false;
    renderProjectHost();
    find("[data-open-host-original]").focus({preventScroll:true});
    say("host", "已忘记保存的登录 · 预览", refreshNoticeMs);
  });
  const hostAllowed = find("[data-host-allow]");
  const hostStopConfirm = find("[data-host-stop-confirm]");
  const cancelHostStop = find("[data-host-stop-cancel]");
  const applyHostStop = find("[data-host-stop-apply]");
  function showHostStopConfirm(open) {
    if (!open && hostStopConfirm.hidden) return;
    hostStopConfirm.hidden = !open;
    accountConfirmBackground.forEach((part) => { part.inert = open; });
    if (open) cancelHostStop.focus({preventScroll:true});
  }
  hostStopConfirm.addEventListener("keydown", (event) => {
    if (event.key !== "Tab") return;
    event.preventDefault();
    (event.target === cancelHostStop ? applyHostStop : cancelHostStop).focus({preventScroll:true});
  });
  hostAllowed.addEventListener("change", () => {
    if (!hostAllowed.checked) {
      hostAllowed.checked = true;
      showHostStopConfirm(true);
      return;
    }
    showHostStopConfirm(false);
    state.host = "运行中";
    renderOptions();
    say("host", "已允许本机被控", refreshNoticeMs);
  });
  find("[data-host-stop-cancel]").addEventListener("click", () => {
    showHostStopConfirm(false);
    hostAllowed.focus({preventScroll:true});
  });
  find("[data-host-stop-apply]").addEventListener("click", () => {
    showHostStopConfirm(false);
    state.host = "未启用";
    renderOptions();
    hostAllowed.focus({preventScroll:true});
    say("host", "已关闭本机被控", refreshNoticeMs);
  });

  const sunshineSaveTimers = new Map();
  function saveSunshinePreview(page) {
    clearTimeout(sunshineSaveTimers.get(page));
    sunshineSaveTimers.delete(page);
    say(page, "已保存。重启被控服务 后生效。");
  }

  function bindSunshineAutosave(panel, page) {
    panel.addEventListener("input", (event) => {
      if (!event.target.matches('input:not([type="checkbox"])')) return;
      clearTimeout(sunshineSaveTimers.get(page));
      sunshineSaveTimers.set(page, setTimeout(() => saveSunshinePreview(page), 650));
    });
    panel.addEventListener("change", (event) => {
      if (event.target.matches('select,input[type="checkbox"]')) saveSunshinePreview(page);
    });
  }

  const displaySource = find("[data-host-display-source]");
  const localDisplays = find("[data-host-local-displays]");
  displaySource?.addEventListener("change", () => {
    localDisplays.disabled = displaySource.value !== "virtual";
    if (localDisplays.disabled) localDisplays.value = "keep";
  });
  bindSunshineAutosave(find("[data-host-settings]"), "host");
  bindSunshineAutosave(find('[data-screen="advanced"] .settings'), "advanced");

  renderOptions();

  root.addEventListener("click", (event) => {
    const button = event.target.closest("button");
    if (openDeviceMenu && button !== openDeviceMenu.button && !openDeviceMenu.menu.contains(event.target)) closeDeviceMenu();
    if (!button || button.disabled || button.hasAttribute("data-refreshing")) return;
    if (button.dataset.page) navigate(button.dataset.page);
    if (button.dataset.deviceAction) {
      const card = button.closest(".device-card");
      if (button.dataset.deviceAction === "连接桌面") openProjectSession(button, card);
      else say("device", `${button.dataset.deviceAction} · ${card.dataset.deviceName} · 预览`);
    }
    if (button.hasAttribute("data-device-more")) {
      if (openDeviceMenu) closeDeviceMenu();
      else {
        const menu = document.getElementById(button.getAttribute("aria-controls"));
        openDeviceMenu = {button, menu};
        menu.hidden = false;
        button.setAttribute("aria-expanded", "true");
        menu.querySelector("button").focus({preventScroll:true});
      }
    }
    if (button.hasAttribute("data-device-unlock")) { openDevicePassword(button); return; }
    if (button.dataset.devicePower) {
      openDevicePowerConfirm(button);
      return;
    }
    if (button.hasAttribute("data-device-copy-open")) showDeviceCopyOptions(true);
    if (button.hasAttribute("data-device-copy-back")) showDeviceCopyOptions(false);
    if (button.dataset.deviceCopy) void copyDeviceAddress(button.dataset.deviceCopy);
    if (button.dataset.copy) say("host", `已复制 ${button.dataset.copy} 地址 · 预览`);
    if (button.hasAttribute("data-restart")) {
      if (sunshineSaveTimers.has("host")) saveSunshinePreview("host");
      find("[data-confirm]").hidden = false;
    }
    if (button.hasAttribute("data-restart-cancel")) find("[data-confirm]").hidden = true;
    const refreshPage = button.dataset.result;
    const refreshAction = refreshActions[refreshPage];
    if (refreshAction) {
      runPreviewRefresh(button, refreshPage, refreshAction);
      return;
    }
    const message = messages[button.dataset.result];
    if (message) {
      if (button.dataset.result === "restart") find("[data-confirm]").hidden = true;
      say(...message);
    }
    if (button.hasAttribute("data-device-signin-action")) {
      navigate("account");
      const action = accountState().action;
      find(action ? `[data-account-${action}]` : '[data-result="account"]').focus({preventScroll:true});
    }
    if (button.hasAttribute("data-account-install")) {
      if (provider.active === "system" && !provider.installed) {
        provider.installed = true;
        find("[data-provider-demo-installed]").checked = true;
        state.network = "未登录";
        renderOptions();
        find("[data-account-signin]").focus({preventScroll:true});
      } else say("account", (providerMac ? "已打开 Tailscale 下载页 · 预览" : "实际启用内置网络服务前会先请求确认 · 预览"));
    }
    if (button.hasAttribute("data-account-resume")) {
      state.network = "已连接";
      renderOptions();
      signOutButton.focus({preventScroll:true});
      say("account", "已恢复 Tailscale 连接 · 预览", refreshNoticeMs);
    }

    if (button.hasAttribute("data-account-signout")) {
      showAccountConfirm(true);
    }
    if (button.hasAttribute("data-account-cancel")) {
      showAccountConfirm(false);
      signOutButton.focus();
    }
    if (button.hasAttribute("data-account-signin")) demoSignIn("account", signOutButton);
    if (button.hasAttribute("data-account-logout")) {
      liveProfile().status = "未登录";
      state.network = "未登录";
      renderOptions();
      find("[data-account-signin]").focus({preventScroll:true});
      say("account", "已退出 Tailscale · 预览", refreshNoticeMs);
    }
    if (button.dataset.category) {
      categoryButtons.forEach((candidate) => candidate.setAttribute("aria-pressed", String(candidate === button)));
      search.value = "";
      filterOptions();
    }
    if (button.hasAttribute("data-help")) {
      const note = find("[data-help-note]");
      note.hidden = !note.hidden;
      button.setAttribute("aria-expanded", String(!note.hidden));
    }
  });

  if (scene === "tray") {
    const trayTrigger = find(".tray-trigger");
    const trayMenu = find(".tray-menu");
    const trayItems = collect(".tray-menu [role=menuitem]");

    function showTrayMenu(open, focusTarget) {
      trayMenu.hidden = !open;
      trayTrigger.setAttribute("aria-expanded", String(open));
      focusTarget?.focus({preventScroll:true});
    }

    function runTrayCommand(command) {
      showTrayMenu(false);
      if (command === "quit") showAccountConfirm(false);
      mainWindow.hidden = command === "quit";
      if (command === "settings") navigate("settings");
      else if (command === "open" && !accountConfirm.hidden) find("[data-account-cancel]").focus({preventScroll:true});
      else if (command === "open") find(".side [aria-current=page]").focus({preventScroll:true});
      else trayTrigger.focus({preventScroll:true});
    }

    trayTrigger.addEventListener("contextmenu", (event) => {
      event.preventDefault();
      showTrayMenu(true, trayItems[0]);
    });
    trayTrigger.addEventListener("click", (event) => {
      if (event.pointerType === "touch") showTrayMenu(trayMenu.hidden, trayMenu.hidden ? trayItems[0] : trayTrigger);
      else runTrayCommand("open");
    });
    trayTrigger.addEventListener("keydown", (event) => {
      if (event.key === "ContextMenu" || (event.key === "F10" && event.shiftKey) || event.key === "ArrowDown") {
        event.preventDefault();
        showTrayMenu(true, trayItems[0]);
      }
    });
    trayMenu.addEventListener("contextmenu", (event) => event.preventDefault());
    trayMenu.addEventListener("click", (event) => {
      const command = event.target.closest("[data-tray-command]")?.dataset.trayCommand;
      if (command) runTrayCommand(command);
    });
    trayMenu.addEventListener("keydown", (event) => {
      const current = trayItems.indexOf(event.target);
      const count = trayItems.length;
      let next;
      switch (event.key) {
        case "ArrowDown": next = (current + 1) % count; break;
        case "ArrowUp": next = (current + count - 1) % count; break;
        case "Home": next = 0; break;
        case "End": next = count - 1; break;
        case "Tab": showTrayMenu(false, trayTrigger); return;
        default: return;
      }
      event.preventDefault();
      trayItems[next].focus({preventScroll:true});
    });
    root.ownerDocument.addEventListener("keydown", (event) => {
      if (event.key === "Escape" && !trayMenu.hidden) {
        event.preventDefault();
        showTrayMenu(false, trayTrigger);
      }
    });
    root.ownerDocument.addEventListener("pointerdown", (event) => {
      if (!trayMenu.hidden && !trayMenu.contains(event.target) && !trayTrigger.contains(event.target)) {
        showTrayMenu(false);
      }
    });
  }

  if (scene === "menu") {
    const statusToggle = find(".status-toggle");
    const statusMenu = find(".status-menu");
    const statusItems = collect(".status-menu [role=menuitem]");

    function setStatusMenu(open, moveFocus = false) {
      statusMenu.hidden = !open;
      statusToggle.setAttribute("aria-expanded", String(open));
      if (moveFocus) (open ? statusItems[0] : statusToggle).focus({preventScroll:true});
    }

    statusToggle.addEventListener("contextmenu", (event) => {
      event.preventDefault();
      setStatusMenu(true, event.detail === 0 && event.pointerType === "");
    });
    statusToggle.addEventListener("click", (event) => {
      if (event.ctrlKey || event.detail === 0) {
        setStatusMenu(true, true);
        return;
      }
      setStatusMenu(false);
      mainWindow.hidden = false;
    });
    statusToggle.addEventListener("keydown", (event) => {
      if (event.key === "ContextMenu" || (event.shiftKey && event.key === "F10") || event.key === "ArrowDown") {
        event.preventDefault();
        setStatusMenu(true, true);
      }
    });

    statusMenu.addEventListener("keydown", (event) => {
      const current = statusItems.indexOf(event.target);
      const size = statusItems.length;
      let next;
      switch (event.key) {
        case "ArrowDown": next = (current + 1) % size; break;
        case "ArrowUp": next = (current + size - 1) % size; break;
        case "Home": next = 0; break;
        case "End": next = size - 1; break;
        case "Tab": setStatusMenu(false, true); return;
        default: return;
      }
      event.preventDefault();
      statusItems[next].focus({preventScroll:true});
    });
    root.ownerDocument.addEventListener("keydown", (event) => {
      if (event.key === "Escape" && !statusMenu.hidden) {
        event.preventDefault();
        setStatusMenu(false, true);
      }
    });
    root.ownerDocument.addEventListener("pointerdown", (event) => {
      if (!statusMenu.contains(event.target) && !statusToggle.contains(event.target)) setStatusMenu(false);
    });
    statusMenu.addEventListener("click", (event) => {
      const command = event.target.closest("[data-status-command]")?.dataset.statusCommand;
      if (!command) return;
      setStatusMenu(false, true);
      if (command === "quit") showAccountConfirm(false);
      mainWindow.hidden = command === "quit";
      if (command === "settings") navigate("settings");
      else if (command === "open" && !accountConfirm.hidden) find("[data-account-cancel]").focus({preventScroll:true});
      else if (command === "open") find(".side [aria-current=page]").focus({preventScroll:true});
    });
  }

  if (globalThis.Tweak) {
    const title = new Tweak({container:find(".titlebar"), onChange:renderOptions});
    title.addSlider(state, "left", {label:"标题左边距", min:12, max:24, unit:"px"});
    title.addSlider(state, "height", {label:"标题栏高度", min:40, max:54, unit:"px"});
    title.addSlider(state, "logo", {label:"主图标大小", min:16, max:36, unit:"px"});
    title.addSlider(state, "alignment", {label:"中文基线微调", min:-2, max:2, unit:"px"});
    const sample = new Tweak({container:find(".workspace"), onChange:renderOptions});
    sample.addSelect(state, "devices", {label:"设备示例", options:["已发现设备","未发现设备"]});
    sample.addSelect(state, "host", {label:"本机被控示例", options:["运行中","未启用"]});
    sample.addSelect(projectHost, "mode", {label:"Sunshine 运行方式", options:[{label:"内置托管",value:"managed"},{label:"独立 Sunshine（参考）",value:"standalone"}]});
    sample.addSelect(projectHost, "access", {label:"本机管理状态（账号场景仅独立版）", options:[{label:"常用设置",value:"ready"},{label:"创建管理账号",value:"create"},{label:"登录 Sunshine",value:"login"},providerMac ? {label:"等待隐私授权",value:"permission"} : {label:"需导入公开证书指纹",value:"certificate"}]});
    const networkOptions = macBuiltInPreview
      ? ["已连接","未登录","等待批准","已暂停","正在启动","状态未知"]
      : providerMac ? ["已连接","未登录","未安装","等待批准","已暂停","正在启动","状态未知"]
      : ["已连接","未登录","未启用","未安装","等待批准","已暂停","正在启动","状态未知"];
    sample.addSelect(state, "network", {label:"Tailscale 状态示例", options:networkOptions});
    sample.addSelect(state, "avatar", {label:"账户头像示例", options:["照片","首字"]});
  }
})();
