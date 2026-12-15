const element = id => document.getElementById(id);
const form = element("upload-form");
const picker = element("picker");
const input = element("photo");
const submit = element("submit");
const service = element("service");
const checkService = element("check-service");
const sourceImage = element("source-image");
const fileName = element("file-name");
const sourceMessage = element("source-message");
const message = element("message");
const sprite = element("sprite");
const spriteFrame = element("sprite-frame");
const playSprite = element("play-sprite");
const makeBeads = element("make-beads");

const JOB_KEY = "ywyg-photo-to-world-job";
const MAX_SOURCE_BYTES = 20 * 1024 * 1024;
const MAX_UPLOAD_BYTES = 4 * 1024 * 1024;
const MAX_EDGE = 1600;
const jobsPath = "./jobs";
const tokenPattern = /^[a-f0-9]{32}$/;
let serviceState = "checking";
let phase = "idle";
let jobToken;
let resultToken;
let stagedPhoto;
let sourceURL;
let selection = 0;
let preparing = false;

function showMessage(node, text, error = false) {
  if (node.textContent !== text) node.textContent = text;
  node.classList.toggle("error", error);
}

function busy() {
  return phase === "uploading" || phase === "processing";
}

function updateControls() {
  input.disabled = busy();
  picker.setAttribute("aria-disabled", String(input.disabled));
  submit.disabled = busy() || serviceState !== "ready" || preparing || !stagedPhoto;
  const label = phase === "failed" && stagedPhoto ? "重试生成并发送" : "生成并送往 T5";
  element("submit-label").textContent = busy() ? "正在生成…" : label;
}

function setStep(id, complete, active) {
  const step = element(id);
  step.toggleAttribute("data-complete", complete);
  if (active) step.setAttribute("aria-current", "step");
  else step.removeAttribute("aria-current");
}

function updateSteps() {
  const generated = phase === "waiting_for_t5" || phase === "delivered";
  const photoReady = Boolean(stagedPhoto || sourceURL || jobToken);
  setStep("photo-step", photoReady, !photoReady && phase === "idle");
  setStep("generate-step", generated, busy() || (phase === "idle" && photoReady));
  setStep("delivery-step", phase === "delivered", phase === "waiting_for_t5");
}

function stopPreview() {
  spriteFrame.removeAttribute("data-animated");
  spriteFrame.removeAttribute("data-playing");
  playSprite.hidden = true;
  playSprite.setAttribute("aria-pressed", "false");
  playSprite.setAttribute("aria-label", "播放角色动作");
}

function showState(state, text = "", characterId = null) {
  phase = state;
  const generated = state === "waiting_for_t5" || state === "delivered";
  element("result-stage").dataset.phase = state;
  element("placeholder").hidden = state !== "idle";
  element("phase-card").hidden = state === "idle" || generated;
  element("result-subtitle").textContent = {
    waiting_for_t5: "已生成 · 等待 T5 领取",
    delivered: "已抵达 T5",
    failed: "可以重新提交或换张照片",
  }[state] || "准备在 World 与你相遇";
  element("phase-title").textContent = {
    uploading: "正在提交照片",
    processing: "正在塑造像素角色",
    failed: "这次创作中断了",
  }[state] || "";
  element("character-preview").hidden = !generated;
  element("delivery-guide").hidden = state !== "delivered";
  element("result-actions").hidden = !generated;
  makeBeads.hidden = !generated;
  if (generated && resultToken !== jobToken) {
    stopPreview();
    resultToken = jobToken;
    sprite.hidden = false;
    element("preview-error").hidden = true;
    sprite.src = "/result/" + jobToken;
    makeBeads.href = "/bead-workshop/" + (characterId
      ? "?" + new URLSearchParams({character: characterId})
      : "#sprite=" + jobToken);
    element("make-beads-label").textContent = characterId ? "用这个角色做拼豆" : "用这个素材做拼豆";
  } else if (!generated && resultToken) {
    resultToken = null;
    sprite.removeAttribute("src");
    stopPreview();
  }
  showMessage(message, text, phase === "failed");
  updateSteps();
  updateControls();
}

async function preparePhoto(url) {
  const image = new Image();
  image.src = url;
  await image.decode();
  const scale = Math.min(1, MAX_EDGE / Math.max(image.naturalWidth, image.naturalHeight));
  const canvas = document.createElement("canvas");
  canvas.width = Math.max(1, Math.round(image.naturalWidth * scale));
  canvas.height = Math.max(1, Math.round(image.naturalHeight * scale));
  const context = canvas.getContext("2d", {alpha: false});
  context.fillStyle = "#fff";
  context.fillRect(0, 0, canvas.width, canvas.height);
  context.drawImage(image, 0, 0, canvas.width, canvas.height);
  const jpeg = await new Promise(resolve => canvas.toBlob(resolve, "image/jpeg", .9));
  if (!jpeg || jpeg.type !== "image/jpeg" || jpeg.size > MAX_UPLOAD_BYTES) {
    throw new Error("图片转换失败，请试一张较小的照片。");
  }
  return jpeg;
}

function newPhotoId() {
  return crypto.randomUUID().replaceAll("-", "");
}

function rememberJob(token) {
  jobToken = token;
  try {
    if (token) sessionStorage.setItem(JOB_KEY, token);
    else sessionStorage.removeItem(JOB_KEY);
  } catch {
    // The job continues when storage is unavailable.
  }
}

async function selectPhoto(file) {
  if (!file || busy()) return;
  const current = ++selection;
  if (file.size > MAX_SOURCE_BYTES || (file.type && !["image/jpeg", "image/png", "image/webp"].includes(file.type))) {
    preparing = false;
    showMessage(sourceMessage, file.size > MAX_SOURCE_BYTES
      ? "照片超过 20 MB，请缩小后再选。"
      : "请选择 JPG、PNG 或 WebP 照片。", true);
    updateControls();
    return;
  }

  preparing = true;
  updateControls();
  showMessage(sourceMessage, "正在读取照片…");
  const url = URL.createObjectURL(file);
  try {
    const jpeg = await preparePhoto(url);
    if (current !== selection) return;
    if (sourceURL) URL.revokeObjectURL(sourceURL);
    stagedPhoto = {jpeg, id: newPhotoId()};
    sourceURL = URL.createObjectURL(jpeg);
    sourceImage.src = sourceURL;
    sourceImage.hidden = false;
    picker.setAttribute("data-photo", "");
    element("picker-label").textContent = "更换照片";
    picker.setAttribute("aria-label", "更换照片");
    fileName.textContent = file.name;
    fileName.title = file.name;
    fileName.hidden = false;
    rememberJob(null);
    showState("idle");
    showMessage(sourceMessage, "");
  } catch {
    if (current === selection) {
      showMessage(sourceMessage, "无法读取这张照片，请换一张可打开的 JPG、PNG 或 WebP。", true);
    }
  } finally {
    URL.revokeObjectURL(url);
    if (current === selection) {
      preparing = false;
      updateControls();
    }
  }
}

async function trackJob(token) {
  while (jobToken === token) {
    try {
      const response = await fetch(jobsPath + "/" + token, {signal: AbortSignal.timeout(10000)});
      if (jobToken !== token) return;
      if (response.status === 404) {
        rememberJob(null);
        if (stagedPhoto) stagedPhoto.id = newPhotoId();
        showState("failed", stagedPhoto
          ? "任务已过期，可以用这张照片重新生成。"
          : "任务已过期或 Mac 接收端已重启，请重新选择照片。");
        return;
      }
      if (!response.ok) throw new Error();
      const {state, characterId} = await response.json();
      if (jobToken !== token) return;
      if (state === "processing") {
        showState(state, "照片已提交给云端。生成完成后，素材会自动排队送往 T5。");
      } else if (state === "waiting_for_t5") {
        stagedPhoto = null;
        showState(state, "素材已生成。T5 联网后会自动领取，你也可以先去做拼豆。", characterId);
      } else if (state === "delivered") {
        stagedPhoto = null;
        showState(state, characterId ? "角色已保存到 T5，可以在 World 里放置了。" : "素材已保存到 T5，可以在 World 里放置了。", characterId);
        return;
      } else if (state === "failed") {
        if (stagedPhoto) stagedPhoto.id = newPhotoId();
        rememberJob(null);
        showState(state, stagedPhoto
          ? "云端生成失败。可查看 Mac 接收端日志，再用这张照片重试。"
          : "云端生成失败。可查看 Mac 接收端日志，然后重新选择照片。");
        return;
      } else {
        throw new Error();
      }
    } catch {
      if (jobToken === token) {
        showMessage(message, "暂时无法读取进度，正在重连 Mac 接收端。", true);
      }
    }
    await new Promise(resolve => setTimeout(resolve, 2000));
  }
}

input.addEventListener("change", () => {
  selectPhoto(input.files[0]);
  input.value = "";
});
picker.addEventListener("click", () => {
  if (!busy()) input.click();
});
picker.addEventListener("dragover", event => {
  if (!event.dataTransfer.types.includes("Files")) return;
  event.preventDefault();
  if (!busy()) picker.setAttribute("data-dragging", "");
});
picker.addEventListener("dragleave", event => {
  if (!picker.contains(event.relatedTarget)) picker.removeAttribute("data-dragging");
});
picker.addEventListener("drop", event => {
  event.preventDefault();
  picker.removeAttribute("data-dragging");
  selectPhoto(event.dataTransfer.files[0]);
});

const reducedMotion = matchMedia("(prefers-reduced-motion: reduce)");
function updateMotionPreference() {
  if (reducedMotion.matches && spriteFrame.hasAttribute("data-playing")) playSprite.click();
  playSprite.hidden = reducedMotion.matches || !spriteFrame.hasAttribute("data-animated");
}
reducedMotion.addEventListener("change", updateMotionPreference);
sprite.addEventListener("load", () => {
  spriteFrame.toggleAttribute("data-animated", sprite.naturalWidth === 64 && sprite.naturalHeight === 32);
  updateMotionPreference();
});
sprite.addEventListener("error", () => {
  if (!resultToken) return;
  sprite.hidden = true;
  element("preview-error").hidden = false;
  stopPreview();
});
playSprite.addEventListener("click", () => {
  const playing = spriteFrame.toggleAttribute("data-playing");
  playSprite.setAttribute("aria-label", playing ? "暂停角色动作" : "播放角色动作");
  playSprite.setAttribute("aria-pressed", String(playing));
});

form.addEventListener("submit", async event => {
  event.preventDefault();
  if (submit.disabled) return;
  showMessage(sourceMessage, "");
  showState("uploading", "正在把照片送到 Mac 接收端。");
  try {
    const response = await fetch(jobsPath, {
      method: "POST",
      headers: {"Content-Type": "image/jpeg", "X-Photo-Id": stagedPhoto.id},
      body: stagedPhoto.jpeg,
      signal: AbortSignal.timeout(30000),
    });
    const token = response.headers.get("X-Result-Token");
    if (response.status === 503) {
      showState("failed", "生图服务未开启或队列已满。请检查服务，或等 T5 领取后再试。");
      checkWorkflow();
    } else if (response.status === 410) {
      stagedPhoto.id = newPhotoId();
      showState("failed", "先前任务已过期，可以重新提交照片。");
    } else if (!response.ok || !tokenPattern.test(token || "")) {
      showState("failed", "提交失败，请查看 Mac 接收端日志后重试。");
    } else {
      rememberJob(token);
      showState("processing", "照片已提交，等待云端生成。");
      trackJob(token);
    }
  } catch {
    showState("failed", "无法确认照片是否已提交。可以重试，已接收的照片会继续原任务。");
  }
});

async function checkWorkflow() {
  serviceState = "checking";
  service.dataset.service = serviceState;
  service.textContent = "正在检查生图服务";
  checkService.disabled = true;
  updateControls();
  try {
    const response = await fetch("./status", {signal: AbortSignal.timeout(10000)});
    if (!response.ok) throw new Error();
    const {workflowEnabled} = await response.json();
    serviceState = workflowEnabled ? "ready" : "offline";
    service.textContent = workflowEnabled ? "生图服务已就绪" : "请以 --workflow-port 启动生图服务";
  } catch {
    serviceState = "offline";
    service.textContent = "未连接到 Mac 接收端";
  }
  service.dataset.service = serviceState;
  checkService.hidden = serviceState === "ready";
  checkService.disabled = false;
  updateControls();
}

checkService.addEventListener("click", checkWorkflow);
let lastJob;
try {
  lastJob = sessionStorage.getItem(JOB_KEY);
} catch {
  // The studio remains available without session storage.
}
if (tokenPattern.test(lastJob || "")) {
  rememberJob(lastJob);
  showState("processing", "正在恢复上一次创作的进度。");
  trackJob(lastJob);
} else {
  updateSteps();
}
checkWorkflow();
