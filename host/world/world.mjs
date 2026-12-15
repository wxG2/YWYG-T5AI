const byId = id => document.getElementById(id);
const canvas = byId("world");
const stage = byId("awaiting");
const list = byId("specimens");
const detail = byId("detail");
const motionPreference = matchMedia("(prefers-reduced-motion: reduce)");
const directions = ["北", "南", "西", "东"];
const fields = {
  first_greeting: "初次见面", species: "种类", personality: "性格", appearance: "外观",
  birth_time: "生日", origin: "来处", likes: "喜欢", dislikes: "不喜欢", habits: "习惯",
  dream: "梦想", backstory: "故事", speaking_style: "说话方式", description: "描述", background: "背景",
};
const titles = new Map();
let view;
let map;
let layout = "";
let selection;
let motion = !motionPreference.matches;
let dragging;

export function drawFrame(canvas, encoded, size) {
  canvas.width = size;
  canvas.height = size;
  const pixels = atob(encoded);
  const context = canvas.getContext("2d");
  const image = context.createImageData(size, size);
  // The T5 saves LVGL's little-endian BGRA bytes verbatim.
  for (let i = 0; i < pixels.length; i += 4) {
    image.data[i] = pixels.charCodeAt(i + 2);
    image.data[i + 1] = pixels.charCodeAt(i + 1);
    image.data[i + 2] = pixels.charCodeAt(i);
    image.data[i + 3] = pixels.charCodeAt(i + 3);
  }
  context.putImageData(image, 0, 0);
  return canvas;
}

function place(cell) {
  return `(${cell % map.cols + 1}, ${Math.floor(cell / map.cols) + 1})`;
}

function assetName(slot) {
  const asset = map.assets[slot];
  return titles.get(asset.character)?.name || asset.character || `素材 ${slot}`;
}

function showDetail() {
  const notes = byId("character-notes");
  notes.replaceChildren();
  detail.hidden = selection == null;
  if (selection == null) return;
  const {slot, cell} = selection;
  const asset = map.assets[slot];
  const card = titles.get(asset.character);
  byId("character-name").textContent = assetName(slot);
  const locations = cell == null
    ? map.cells.flatMap((value, index) => value === slot ? [place(index)] : [])
    : [place(cell)];
  byId("character-location").textContent = locations.join(" · ");
  for (const [field, label] of Object.entries(fields)) {
    if (!card?.[field]) continue;
    const term = document.createElement("dt");
    const value = document.createElement("dd");
    term.textContent = label;
    value.textContent = card[field];
    notes.append(term, value);
  }
}

function select(slot, cell) {
  selection = slot == null ? undefined : {slot, cell};
  for (const button of list.querySelectorAll("button")) {
    button.setAttribute("aria-pressed", String(Number(button.dataset.slot) === slot));
  }
  view?.highlight(slot, cell);
  showDetail();
  if (selection) detail.scrollIntoView({block: "nearest"});
}

function renderIndex() {
  const previousFocus = list.contains(document.activeElement) ? document.activeElement.dataset.slot : undefined;
  list.replaceChildren();
  const counts = new Map();
  for (const slot of map.cells) {
    if (slot) counts.set(slot, (counts.get(slot) || 0) + 1);
  }
  const total = Array.from(counts.values()).reduce((sum, count) => sum + count, 0);
  byId("count").hidden = false;
  byId("count").textContent = `${total} 件`;
  const empty = byId("index-empty");
  empty.textContent = "在 T5 放置素材后，图鉴会自动更新。";
  empty.hidden = counts.size > 0;
  for (const [slot, count] of counts) {
    const item = document.createElement("li");
    const button = document.createElement("button");
    const thumbnail = drawFrame(document.createElement("canvas"), map.assets[slot].frames[0], map.edge);
    const name = document.createElement("span");
    const amount = document.createElement("small");
    thumbnail.setAttribute("aria-hidden", "true");
    name.textContent = assetName(slot);
    amount.textContent = `×${count}`;
    button.type = "button";
    button.className = "specimen";
    button.dataset.slot = slot;
    button.setAttribute("aria-pressed", String(selection?.slot === slot));
    button.append(thumbnail, name, amount);
    item.append(button);
    list.append(item);
  }
  if (previousFocus) list.querySelector(`[data-slot="${previousFocus}"]`)?.focus();
  showDetail();
}

async function loadCharacter(id, requestedLayout) {
  try {
    const response = await fetch(`./character/${encodeURIComponent(id)}`, {signal: AbortSignal.timeout(2500)});
    if (!response.ok || layout !== requestedLayout) return;
    const card = await response.json();
    if (layout !== requestedLayout) return;
    titles.set(id, card);
    // Update labels in place so an incoming name doesn't interrupt keyboard navigation.
    for (const button of list.querySelectorAll("button")) {
      const slot = Number(button.dataset.slot);
      if (map.assets[slot].character === id) button.querySelector("span").textContent = assetName(slot);
    }
    if (selection && map.assets[selection.slot].character === id) showDetail();
  } catch {
    // The synced pixels and fallback name remain available if the local card is missing.
  }
}

function showMap(next, key) {
  if (selection && (!next.assets[selection.slot]
    || next.assets[selection.slot].character !== map.assets[selection.slot].character
    || next.assets[selection.slot].frames[0] !== map.assets[selection.slot].frames[0]
    || (selection.cell != null && next.cells[selection.cell] !== selection.slot))) {
    selection = undefined;
  }
  map = next;
  layout = key;
  if (view) {
    canvas.hidden = false;
    stage.hidden = true;
    byId("stage-tools").hidden = false;
    byId("view-hint").hidden = false;
    byId("compass").hidden = false;
    view.setMap(map, drawFrame);
    view.highlight(selection?.slot, selection?.cell);
  }
  renderIndex();
  const ids = new Set(Object.values(map.assets).map(asset => asset.character).filter(Boolean));
  for (const id of titles.keys()) {
    if (!ids.has(id)) titles.delete(id);
  }
  for (const id of ids) {
    if (!titles.has(id)) void loadCharacter(id, key);
  }
}

function connection(kind, label) {
  const element = byId("connection");
  if (element.dataset.state !== kind) {
    element.dataset.state = kind;
    element.textContent = label;
  }
}

async function poll() {
  try {
    const response = await fetch(`./state?layout=${layout}`, {signal: AbortSignal.timeout(2400)});
    if (!response.ok) throw new Error("World receiver unavailable");
    const state = await response.json();
    if (state.map) showMap(state.map, state.layout);
    if (state.pose) {
      view?.setPose(state.pose);
      byId("position").textContent = `T5 · ${place(state.pose.cell)} · 朝${directions[state.pose.facing]}`;
    }
    if (state.online) connection("live", "T5 实时同步");
    else if (map) connection("stale", "T5 离线 · 保留最近画面");
    else connection("waiting", "等待 T5 同步");
  } catch {
    connection("reconnecting", "正在重新连接");
  } finally {
    window.setTimeout(poll, document.hidden ? 1600 : 320);
  }
}

function updateMotion(enabled) {
  motion = enabled;
  view?.setMotion(enabled);
  byId("motion").textContent = enabled ? "暂停动画" : "开启动画";
}

try {
  const {Diorama} = await import("./diorama.mjs");
  view = new Diorama(canvas, byId("compass").querySelector("i"));
} catch {
  byId("stage-title").textContent = "3D 场景暂时不可用";
  byId("stage-hint").textContent = "请确认 Three.js 已安装且浏览器支持 WebGL 2。同步后仍可查阅世界图鉴。";
}
updateMotion(motion);
motionPreference.addEventListener("change", event => updateMotion(!event.matches));

byId("left").addEventListener("click", () => view.turn(-Math.PI / 4));
byId("right").addEventListener("click", () => view.turn(Math.PI / 4));
byId("reset").addEventListener("click", () => view.reset());
byId("motion").addEventListener("click", () => updateMotion(!motion));
byId("close-card").addEventListener("click", () => {
  const button = list.querySelector(`[data-slot="${selection?.slot}"]`);
  select();
  button?.focus();
});
list.addEventListener("click", event => {
  const button = event.target.closest("button");
  if (button) select(Number(button.dataset.slot));
});

canvas.addEventListener("pointerdown", event => {
  if (!event.isPrimary || event.button !== 0) return;
  dragging = {id: event.pointerId, x: event.clientX, y: event.clientY, moved: false};
  canvas.setPointerCapture(event.pointerId);
});
canvas.addEventListener("pointermove", event => {
  if (!dragging || dragging.id !== event.pointerId) return;
  const dx = event.clientX - dragging.x;
  if (!dragging.moved && Math.abs(dx) < 5) return;
  dragging.moved = true;
  dragging.x = event.clientX;
  view.turn(-dx * .008);
});
canvas.addEventListener("pointerup", event => {
  if (!dragging || dragging.id !== event.pointerId) return;
  if (!dragging.moved && Math.abs(event.clientY - dragging.y) < 6) {
    const hit = view.pick(event.clientX, event.clientY);
    if (hit) select(hit.slot, hit.cell);
  }
  dragging = undefined;
});
canvas.addEventListener("lostpointercapture", () => { dragging = undefined; });

void poll();
