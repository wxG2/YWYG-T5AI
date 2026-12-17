import {countBeads, MAX_EDGE, replaceColor} from './pattern.mjs';
import {drawBoard, makeCsv, renderPattern} from './render.mjs';

const element = id => document.getElementById(id);
const upload = element('upload');
const character = element('character');
const characterPath = element('character-path');
const characterFrames = element('character-frames');
const paletteInput = element('palette');
const widthInput = element('width');
const heightInput = element('height');
const limitInput = element('limit');
const brush = element('brush');
const usedColors = element('used-colors');
const replacement = element('replace-to');
const stage = element('stage');
const board = element('board');
const ctx = board.getContext('2d');
const tools = [...document.querySelectorAll('[data-tool]')];
const presets = [...document.querySelectorAll('[data-size]')];
const inspectorTabs = [...document.querySelectorAll('.inspector-tabs [role="tab"]')];
const historyLimit = 40;
const characters = new Map();

let palettes = new Map();
let source, current, gesture, cursor, animation;
const past = [];
const future = [];
let tool = 'pan';
let highlight, colorOptions;
let zoom = 1;
let loading = false;
let converting = false;
let loadVersion = 0;
let revision = 0;
let timer, nextJob, activeJob, workerImage;
let worker;

function status(message) {
  const notice = element('status');
  notice.textContent = message;
  notice.classList.toggle('error', message.includes('失败'));
}

function showSourceError(message) {
  const node = element('source-error');
  node.hidden = !message;
  node.textContent = message;
}

function settingsFromInputs() {
  if (![widthInput, heightInput].every(input => input.value && input.validity.valid)) return null;
  return {
    paletteId: paletteInput.value,
    width: widthInput.valueAsNumber,
    height: heightInput.valueAsNumber,
    fit: element('fit').checked,
    limit: element('unlimited').checked ? null : limitInput.valueAsNumber,
    limitValue: limitInput.valueAsNumber,
    dither: element('dither').checked,
    removeBackground: element('remove-background').checked,
  };
}

function updateSettingsLabels() {
  const unlimited = element('unlimited').checked;
  limitInput.disabled = unlimited;
  element('limit-value').textContent = unlimited ? '不限色' : `${limitInput.value} 色`;
  for (const button of presets) {
    const active = button.dataset.size === widthInput.value && button.dataset.size === heightInput.value;
    button.setAttribute('aria-pressed', active);
  }
}

function showSettings(settings) {
  paletteInput.value = settings.paletteId;
  widthInput.value = settings.width;
  heightInput.value = settings.height;
  element('fit').checked = settings.fit;
  element('unlimited').checked = settings.limit === null;
  limitInput.value = settings.limitValue;
  element('dither').checked = settings.dither;
  element('remove-background').checked = settings.removeBackground;
  updateSettingsLabels();
}

async function decode(blob) {
  const bitmap = await createImageBitmap(blob);
  try {
    const scale = Math.min(1, 2048 / Math.max(bitmap.width, bitmap.height));
    const canvas = document.createElement('canvas');
    canvas.width = Math.max(1, Math.round(bitmap.width * scale));
    canvas.height = Math.max(1, Math.round(bitmap.height * scale));
    const context = canvas.getContext('2d', {willReadFrequently: true});
    context.imageSmoothingQuality = 'high';
    context.drawImage(bitmap, 0, 0, canvas.width, canvas.height);
    return context.getImageData(0, 0, canvas.width, canvas.height);
  } finally {
    bitmap.close();
  }
}

async function fetchBlob(url, missing = '找不到该角色的图片。') {
  const response = await fetch(url);
  if (!response.ok) throw new Error(response.status === 404 ? missing : '无法读取图片，请重试。');
  return response.blob();
}

async function loadImage(name, getBlob, {role, frame} = {}) {
  const request = ++loadVersion;
  showSourceError('');
  loading = true;
  syncControls();
  status('正在读取图片…');
  try {
    const blob = await getBlob();
    let image;
    try {
      image = await decode(blob);
    } catch {
      throw new Error('无法打开该图片，请选择浏览器支持的 JPG、PNG 或 WebP 文件。');
    }
    if (request !== loadVersion) return;
    finishGesture();
    revision++;
    clearTimeout(timer);
    nextJob = null;
    converting = false;
    const previousRole = source?.role;
    if (source) URL.revokeObjectURL(source.preview);
    source = {name, image, role, frame, preview: URL.createObjectURL(blob)};
    character.value = role?.id ?? '';
    if (!role) characterPath.value = '';
    updateFrameOptions(previousRole);
    element('source-image').src = source.preview;
    element('source-name').textContent = name;
    element('source-name').title = name;
    element('source-preview').hidden = !characterFrames.hidden;
    element('source-instruction').hidden = true;
    past.length = 0;
    future.length = 0;
    current = null;
    colorOptions = null;
    highlight = null;
    markPosition(null);
    zoom = 1;
    loading = false;
    status('');
    updatePanels();
    scheduleConversion();
  } catch (error) {
    if (request !== loadVersion) return;
    loading = false;
    character.value = source?.role?.id ?? '';
    syncControls();
    status('');
    showSourceError(error.message);
  }
}

function loadUpload(file) {
  if (!file) return;
  if (file.type && !file.type.startsWith('image/')) {
    showSourceError('请选择图片文件。');
    return;
  }
  loadImage(file.name, () => file);
}

function frameBlob(frame) {
  frame.blob ??= fetchBlob(frame.url).catch(error => {
    frame.blob = null;
    throw error;
  });
  return frame.blob;
}

function loadFrame(role, frame) {
  if (!loading && source?.frame === frame) return;
  loadImage(role.name, () => frameBlob(frame), {role, frame});
}

function updateFrameOptions(previousRole) {
  const {role, frame} = source;
  if (role !== previousRole) {
    characterFrames.replaceChildren();
    if (role?.frames.length > 1) {
      for (const option of role.frames) {
        const button = document.createElement('button');
        const thumbnail = document.createElement('img');
        thumbnail.alt = '';
        thumbnail.hidden = true;
        button.type = 'button';
        button.append(thumbnail, option.label);
        button.addEventListener('click', () => loadFrame(role, option));
        characterFrames.append(button);
        frameBlob(option).then(blob => {
          if (!thumbnail.isConnected) return;
          const url = URL.createObjectURL(blob);
          thumbnail.onload = thumbnail.onerror = () => URL.revokeObjectURL(url);
          thumbnail.src = url;
          thumbnail.hidden = false;
        }).catch(() => {});
      }
    }
    characterFrames.hidden = !characterFrames.children.length;
  }
  Array.from(characterFrames.children).forEach((button, index) => {
    button.setAttribute('aria-pressed', String(role.frames[index] === frame));
  });
}

function loadCharacter(value) {
  const input = value.trim();
  const match = input.match(/^(?:file:\/\/)?(?:.*\/)?generated\/characters\/([a-z0-9_]{1,32})\/(imgae_1\.jpeg|image_[12]\.(?:jpeg|jpg|png|webp))$/);
  const id = match?.[1] ?? input;
  if (!/^[a-z0-9_]{1,32}$/.test(id)) {
    showSourceError('请输入角色 ID，或 generated/characters 下的原图路径。');
    return;
  }
  const listed = characters.get(id);
  const images = listed?.images.slice() ?? ['original'];
  const filename = match?.[2];
  const index = filename?.startsWith('image_2.') && listed?.images.length === 2 ? 1 : 0;
  if (filename) images[index] = filename;
  const role = {
    id,
    name: listed?.name ?? id,
    frames: images.map((image, position) => ({
      url: `characters/${id}/${image}?pose=first`,
      label: `图 ${image.startsWith('image_2.') ? 2 : position + 1} 首帧`,
    })),
  };
  loadFrame(role, role.frames[index]);
}

function scheduleConversion() {
  updateSettingsLabels();
  const settings = settingsFromInputs();
  if (!source || !settings || !palettes.has(settings.paletteId)) return;
  finishGesture();
  const id = ++revision;
  const input = source;
  clearTimeout(timer);
  nextJob = null;
  if (current && Object.keys(settings).every(key => settings[key] === current.settings[key])) {
    converting = false;
    syncControls();
    status('');
    return;
  }
  converting = true;
  syncControls();
  status('正在转换图纸…');

  timer = setTimeout(async () => {
    let processed;
    if (input.frame && settings.removeBackground) {
      input.frame.foreground ??= fetchBlob(input.frame.url + '&background=remove').then(decode).catch(() => null);
      processed = await input.frame.foreground;
    }
    if (id !== revision || input !== source) return;
    nextJob = {
      id, settings, image: processed || input.image, preprocessed: Boolean(processed),
      palette: palettes.get(settings.paletteId).entries,
    };
    runNextJob();
  }, 120);
}

function runNextJob() {
  if (activeJob || !nextJob) return;
  activeJob = nextJob;
  nextJob = null;
  if (!worker) {
    try {
      worker = new Worker(new URL('convert-worker.mjs', import.meta.url), {type: 'module'});
    } catch {
      conversionFailed();
      return;
    }
    worker.onmessage = ({data: result}) => {
      const {settings, id} = activeJob;
      activeJob = null;
      if (id === revision) {
        if (result.error) {
          conversionFailed();
          return;
        }
        converting = false;
        const sameBoard = current?.settings.width === settings.width && current.settings.height === settings.height;
        highlight = null;
        markPosition(null);
        commit({matrix: result.matrix, settings});
        if (!sameBoard) setZoom(1, true);
        status('');
      }
      runNextJob();
    };
    worker.onerror = () => {
      if (activeJob?.id === revision) {
        conversionFailed();
      } else {
        resetWorker();
        activeJob = null;
        runNextJob();
      }
    };
  }
  if (workerImage !== activeJob.image) {
    workerImage = activeJob.image;
    worker.postMessage({image: workerImage});
  }
  const {id, settings, palette, preprocessed} = activeJob;
  worker.postMessage({id, settings, palette, preprocessed});
}

function resetWorker() {
  worker?.terminate();
  worker = undefined;
  workerImage = undefined;
}

function conversionFailed() {
  resetWorker();
  activeJob = null;
  converting = false;
  if (current) showSettings(current.settings);
  else element('summary').textContent = '图纸尚未生成';
  syncControls();
  status('图纸转换失败。请调整参数或重新选择图片。');
}

function commit(snapshot) {
  if (current) {
    past.push(current);
    if (past.length > historyLimit) past.shift();
  }
  future.length = 0;
  current = snapshot;
  updatePanels();
}

function useHistory(from, to, notice) {
  if (!editable() || !from.length) return;
  finishGesture();
  if (!from.length) return;
  to.push(current);
  current = from.pop();
  showSettings(current.settings);
  markPosition(null);
  highlight = null;
  updatePanels();
  setZoom(zoom, true);
  status(notice);
}

function editable() {
  return current && !loading && !converting;
}

function setColorOptions(select, palette) {
  select.replaceChildren(...palette.entries.map(color =>
    new Option(color.name ? `${color.code} · ${color.name}` : color.code, color.code)));
}

function paintSwatch(swatch, hex) {
  swatch.style.setProperty('--color', hex);
}

function refreshBrush() {
  const color = current && palettes.get(current.settings.paletteId).colors.get(brush.value);
  paintSwatch(element('brush-sample'), color?.hex ?? '#f3f0e8');
  for (const button of usedColors.children) {
    button.setAttribute('aria-pressed', String(button.dataset.brushCode === brush.value));
  }
}

function syncControls() {
  const ready = Boolean(editable());
  for (const button of tools) button.disabled = !ready;
  for (const button of usedColors.children) button.disabled = !ready;
  brush.disabled = !ready;
  element('undo').disabled = !ready || !past.length;
  element('redo').disabled = !ready || !future.length;
  element('export-png').disabled = !ready;
  element('export-csv').disabled = !ready;
  element('replace').disabled = !ready || !highlight || highlight === replacement.value;
  replacement.disabled = !ready;
  element('zoom-in').disabled = !current || zoom >= 4;
  element('zoom-out').disabled = !current || zoom <= .5;
  element('zoom-fit').disabled = !current;
  element('zoom-value').textContent = `${Math.round(zoom * 100)}%`;
  stage.setAttribute('aria-busy', String(loading || converting));
  element('try-sample').disabled = loading || converting;
}

function updatePanels() {
  board.hidden = !current;
  element('empty').hidden = Boolean(current);
  element('materials-list').hidden = !current;
  element('materials-empty').hidden = Boolean(current);
  element('replace-control').hidden = true;
  if (!current) {
    element('summary').textContent = source ? '正在准备图纸' : '等待导入作品';
    element('bead-total').textContent = '按色号统计用量';
    element('material-count').hidden = true;
    usedColors.hidden = true;
    syncControls();
    return;
  }
  const {matrix, settings} = current;
  const palette = palettes.get(settings.paletteId);
  const counts = countBeads(matrix);
  const total = counts.reduce((sum, [, count]) => sum + count, 0);
  element('summary').textContent = `${settings.width} × ${settings.height} 格 · ${palette.label}`;
  element('bead-total').textContent = `${counts.length} 色 · 共 ${total.toLocaleString('zh-CN')} 颗`;
  element('material-count').textContent = `${counts.length} 色`;
  element('material-count').hidden = false;
  element('materials-list').hidden = !counts.length;
  element('materials-empty').hidden = Boolean(counts.length);
  element('materials-empty').textContent = '图纸中还没有豆子。';
  if (colorOptions !== palette) {
    setColorOptions(brush, palette);
    setColorOptions(replacement, palette);
    if (counts.length) brush.value = counts[0][0];
    colorOptions = palette;
  }
  renderUsedColors(counts, palette);
  refreshBrush();
  if (!counts.some(([code]) => code === highlight)) highlight = null;
  renderMaterials(counts, palette);
  syncControls();
  queueDraw();
}

function renderUsedColors(counts, palette) {
  const selected = document.activeElement?.dataset.brushCode;
  const colors = counts.slice(0, 5).map(([code]) => palette.colors.get(code));
  usedColors.replaceChildren(...colors.map(({code, name, hex}) => {
    const button = document.createElement('button');
    const swatch = document.createElement('span');
    button.type = 'button';
    button.dataset.brushCode = code;
    button.title = name ? `${code} · ${name}` : code;
    button.setAttribute('aria-label', `用 ${button.title} 作画`);
    swatch.className = 'swatch';
    swatch.setAttribute('aria-hidden', 'true');
    paintSwatch(swatch, hex);
    button.append(swatch);
    return button;
  }));
  usedColors.hidden = !colors.length;
  if (selected) {
    const button = [...usedColors.children].find(item => item.dataset.brushCode === selected);
    (button ?? brush).focus({preventScroll: true});
  }
}

function renderMaterials(counts, palette) {
  const list = element('materials-list');
  const selected = document.activeElement?.dataset.code;
  list.replaceChildren(...counts.map(([code, quantity]) => {
    const button = document.createElement('button');
    const swatch = document.createElement('span');
    const label = document.createElement('span');
    const count = document.createElement('span');
    button.type = 'button';
    button.className = 'material-row';
    button.dataset.code = code;
    const color = palette.colors.get(code);
    button.title = color.name ? `${code} · ${color.name}` : code;
    button.setAttribute('aria-pressed', String(highlight === code));
    swatch.className = 'swatch';
    swatch.setAttribute('aria-hidden', 'true');
    paintSwatch(swatch, color.hex);
    label.textContent = code;
    count.textContent = `${quantity} 颗`;
    button.append(swatch, label, count);
    return button;
  }));
  if (selected) list.querySelector(`[data-code="${selected}"]`)?.focus({preventScroll: true});
  element('replace-control').hidden = !highlight;
  element('replace-from').textContent = highlight ?? '';
  if (highlight === replacement.value) {
    replacement.value = palette.entries.find(color => color.code !== highlight).code;
  }
}

function queueDraw() {
  if (animation) return;
  animation = requestAnimationFrame(() => {
    animation = 0;
    draw();
  });
}

function draw() {
  if (!current) return;
  const {width, height, paletteId} = current.settings;
  const ideal = Math.min((stage.clientWidth - 28) / width, (stage.clientHeight - 28) / height, 34);
  const unit = Math.max(1, ideal * zoom);
  const cssWidth = width * unit;
  const cssHeight = height * unit;
  const dpi = Math.min(devicePixelRatio, 2, 4096 / Math.max(cssWidth, cssHeight));
  board.style.width = `${cssWidth}px`;
  board.style.height = `${cssHeight}px`;
  const pixelWidth = Math.round(cssWidth * dpi);
  const pixelHeight = Math.round(cssHeight * dpi);
  if (board.width !== pixelWidth) board.width = pixelWidth;
  if (board.height !== pixelHeight) board.height = pixelHeight;
  ctx.setTransform(pixelWidth / cssWidth, 0, 0, pixelHeight / cssHeight, 0, 0);
  drawBoard(ctx, gesture?.matrix ?? current.matrix, palettes.get(paletteId).colors, unit, {
    grid: element('grid').checked,
    codes: element('codes').checked,
    highlight,
    cursor: document.activeElement === board ? cursor : null,
  });
}

function setZoom(value, center = false) {
  const previous = board.getBoundingClientRect();
  const viewport = stage.getBoundingClientRect();
  const x = viewport.left + stage.clientWidth / 2;
  const y = viewport.top + stage.clientHeight / 2;
  const anchorX = center || !previous.width ? .5 : (x - previous.left) / previous.width;
  const anchorY = center || !previous.height ? .5 : (y - previous.top) / previous.height;
  zoom = Math.max(.5, Math.min(4, value));
  if (current) {
    draw();
    const next = board.getBoundingClientRect();
    stage.scrollLeft += next.left + anchorX * next.width - x;
    stage.scrollTop += next.top + anchorY * next.height - y;
  }
  syncControls();
}

function setTool(next) {
  tool = next;
  board.dataset.tool = next;
  for (const button of tools) button.setAttribute('aria-pressed', String(button.dataset.tool === next));
}

function cellAt(event) {
  const bounds = board.getBoundingClientRect();
  const {width, height} = current.settings;
  const x = Math.floor((event.clientX - bounds.left) / bounds.width * width);
  const y = Math.floor((event.clientY - bounds.top) / bounds.height * height);
  if (x < 0 || x >= width || y < 0 || y >= height) return null;
  return [x, y];
}

function markPosition(cell) {
  cursor = cell;
  const value = cell && (gesture?.matrix ?? current.matrix)[cell[1]][cell[0]];
  element('position').textContent = cell ? `${cell[0] + 1}, ${cell[1] + 1}${value ? ' · ' + value : ''}` : '';
  queueDraw();
}

function finishGesture() {
  if (!gesture) return;
  const finished = gesture;
  gesture = null;
  if (board.hasPointerCapture(finished.pointer)) board.releasePointerCapture(finished.pointer);
  if (finished.changed) commit({...current, matrix: finished.matrix});
  else queueDraw();
}

function stroke(from, to) {
  let [x, y] = from;
  const [endX, endY] = to;
  const dx = Math.abs(endX - x);
  const dy = -Math.abs(endY - y);
  const sx = Math.sign(endX - x);
  const sy = Math.sign(endY - y);
  let error = dx + dy;
  for (;;) {
    if (gesture.matrix[y][x] !== gesture.code) {
      gesture.matrix[y][x] = gesture.code;
      gesture.changed = true;
    }
    if (x === endX && y === endY) break;
    const doubled = 2 * error;
    if (doubled >= dy) {
      error += dy;
      x += sx;
    }
    if (doubled <= dx) {
      error += dx;
      y += sy;
    }
  }
  gesture.last = to;
  markPosition(to);
}

function pick([x, y]) {
  const code = current.matrix[y][x];
  if (!code) return;
  brush.value = code;
  refreshBrush();
  setTool('paint');
  status(`画笔已选中 ${code}。`);
}

function saveBlob(blob, name, extension, type) {
  const filename = name.replace(/\.[^.]+$/, '').replace(/[<>:"/\\|?*]/g, '_');
  const link = document.createElement('a');
  link.download = `${filename}-${type}.${extension}`;
  link.href = URL.createObjectURL(blob);
  document.body.append(link);
  link.click();
  link.remove();
  setTimeout(() => URL.revokeObjectURL(link.href), 1000);
}

upload.addEventListener('change', () => {
  loadUpload(upload.files[0]);
  upload.value = '';
});
element('stage-upload').addEventListener('click', () => upload.click());
element('source-upload').addEventListener('click', () => upload.click());
element('try-sample').addEventListener('click', () => {
  loadImage('砖路橘', () => fetchBlob('/studio-assets/bead-sample.png', '找不到示例图片，请刷新页面重试。'));
});
character.addEventListener('change', () => {
  if (character.value) {
    characterPath.value = character.value;
    loadCharacter(character.value);
  }
});
element('character-form').addEventListener('submit', event => {
  event.preventDefault();
  const details = event.currentTarget.closest('details');
  details.open = false;
  details.querySelector('summary').focus();
  loadCharacter(characterPath.value);
});

for (const tab of inspectorTabs) {
  tab.addEventListener('click', () => {
    for (const other of inspectorTabs) {
      const active = other === tab;
      other.setAttribute('aria-selected', String(active));
      other.tabIndex = active ? 0 : -1;
      element(other.getAttribute('aria-controls')).hidden = !active;
    }
  });
  tab.addEventListener('keydown', event => {
    const index = inspectorTabs.indexOf(tab);
    const next = {
      ArrowLeft: (index - 1 + inspectorTabs.length) % inspectorTabs.length,
      ArrowRight: (index + 1) % inspectorTabs.length,
      Home: 0,
      End: inspectorTabs.length - 1,
    }[event.key];
    if (next === undefined) return;
    event.preventDefault();
    inspectorTabs[next].focus();
    inspectorTabs[next].click();
  });
}

for (const eventName of ['dragenter', 'dragover']) {
  stage.addEventListener(eventName, event => {
    if (!event.dataTransfer.types.includes('Files')) return;
    event.preventDefault();
    stage.classList.add('dragover');
  });
}
stage.addEventListener('dragleave', event => {
  if (!stage.contains(event.relatedTarget)) stage.classList.remove('dragover');
});
stage.addEventListener('drop', event => {
  event.preventDefault();
  stage.classList.remove('dragover');
  loadUpload(event.dataTransfer.files[0]);
});

for (const input of [paletteInput, element('fit'), element('unlimited'), element('dither'), element('remove-background')]) {
  input.addEventListener('change', scheduleConversion);
}
limitInput.addEventListener('input', scheduleConversion);
for (const input of [widthInput, heightInput]) {
  input.addEventListener('input', scheduleConversion);
  input.addEventListener('change', () => {
    if (input.validity.valid && input.value) return;
    input.value = Math.max(1, Math.min(MAX_EDGE, Math.round(input.valueAsNumber || Number(input.defaultValue))));
    scheduleConversion();
  });
}
for (const button of presets) {
  button.addEventListener('click', () => {
    widthInput.value = button.dataset.size;
    heightInput.value = button.dataset.size;
    scheduleConversion();
  });
}

for (const button of tools) {
  button.addEventListener('click', () => setTool(button.dataset.tool));
}
brush.addEventListener('change', () => {
  refreshBrush();
  setTool('paint');
});
usedColors.addEventListener('click', event => {
  const code = event.target.closest('[data-brush-code]')?.dataset.brushCode;
  if (!code || !editable()) return;
  brush.value = code;
  refreshBrush();
  setTool('paint');
});
for (const input of [element('grid'), element('codes')]) input.addEventListener('change', queueDraw);
element('zoom-in').addEventListener('click', () => setZoom(zoom * 1.25));
element('zoom-out').addEventListener('click', () => setZoom(zoom / 1.25));
element('zoom-fit').addEventListener('click', () => setZoom(1, true));
element('undo').addEventListener('click', () => useHistory(past, future, '已撤销上一步。'));
element('redo').addEventListener('click', () => useHistory(future, past, '已重做上一步。'));
new ResizeObserver(queueDraw).observe(stage);

board.addEventListener('pointerdown', event => {
  if (!editable() || gesture || event.button !== 0) return;
  const cell = cellAt(event);
  if (!cell) return;
  board.focus({preventScroll: true});
  markPosition(cell);
  if (tool === 'pick') {
    pick(cell);
    return;
  }
  board.setPointerCapture(event.pointerId);
  gesture = {pointer: event.pointerId};
  if (tool === 'pan') {
    Object.assign(gesture, {pan: [event.clientX + stage.scrollLeft, event.clientY + stage.scrollTop]});
    return;
  }
  gesture.code = tool === 'erase' ? null : brush.value;
  gesture.matrix = current.matrix.map(row => row.slice());
  stroke(cell, cell);
});
board.addEventListener('pointermove', event => {
  if (!current) return;
  if (!gesture) {
    markPosition(cellAt(event));
    return;
  }
  if (gesture.pointer !== event.pointerId) return;
  if (gesture.pan) {
    stage.scrollLeft = gesture.pan[0] - event.clientX;
    stage.scrollTop = gesture.pan[1] - event.clientY;
    return;
  }
  const cell = cellAt(event);
  if (cell) stroke(gesture.last ?? cell, cell);
  else gesture.last = null;
});
for (const eventName of ['pointerup', 'pointercancel', 'lostpointercapture']) {
  board.addEventListener(eventName, event => {
    if (gesture?.pointer === event.pointerId) finishGesture();
  });
}
board.addEventListener('pointerleave', () => {
  if (!gesture && document.activeElement !== board) markPosition(null);
});
board.addEventListener('focus', () => {
  if (current && !cursor) markPosition([0, 0]);
});
board.addEventListener('blur', queueDraw);
board.addEventListener('keydown', event => {
  if (!editable() || gesture) return;
  const directions = {ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1]};
  const [x, y] = cursor ?? [0, 0];
  const delta = directions[event.key];
  if (delta) {
    event.preventDefault();
    const {width, height} = current.settings;
    const next = [Math.max(0, Math.min(width - 1, x + delta[0])), Math.max(0, Math.min(height - 1, y + delta[1]))];
    markPosition(next);
    const bounds = board.getBoundingClientRect();
    const viewport = stage.getBoundingClientRect();
    const px = bounds.left + (next[0] + .5) * bounds.width / width;
    const py = bounds.top + (next[1] + .5) * bounds.height / height;
    if (px < viewport.left || px > viewport.right || py < viewport.top || py > viewport.bottom) {
      stage.scrollLeft += px - viewport.left - stage.clientWidth / 2;
      stage.scrollTop += py - viewport.top - stage.clientHeight / 2;
    }
  } else if ((event.key === 'Enter' || event.key === ' ') && tool !== 'pan') {
    event.preventDefault();
    if (tool === 'pick') {
      pick([x, y]);
      return;
    }
    const code = tool === 'erase' ? null : brush.value;
    if (current.matrix[y][x] === code) return;
    const matrix = current.matrix.map((row, index) => index === y ? row.slice() : row);
    matrix[y][x] = code;
    commit({...current, matrix});
    markPosition([x, y]);
  }
});
document.addEventListener('keydown', event => {
  if ((!event.ctrlKey && !event.metaKey) || event.altKey || event.key.toLowerCase() !== 'z'
      || event.target.matches?.('input, textarea, select') || !editable()) return;
  event.preventDefault();
  if (event.shiftKey) useHistory(future, past, '已重做上一步。');
  else useHistory(past, future, '已撤销上一步。');
});

element('materials-list').addEventListener('click', event => {
  const code = event.target.closest('[data-code]')?.dataset.code;
  if (!code || !editable()) return;
  highlight = highlight === code ? null : code;
  updatePanels();
});
replacement.addEventListener('change', syncControls);
element('replace').addEventListener('click', () => {
  if (!editable() || !highlight || highlight === replacement.value) return;
  const from = highlight;
  highlight = replacement.value;
  commit({...current, matrix: replaceColor(current.matrix, from, highlight)});
  status(`已将 ${from} 替换为 ${highlight}。`);
});
element('export-png').addEventListener('click', () => {
  if (!editable()) return;
  const canvas = renderPattern(current.matrix, palettes.get(current.settings.paletteId));
  const name = source.name;
  canvas.toBlob(blob => {
    if (blob) saveBlob(blob, name, 'png', '拼豆图纸');
    else if (!blob) status('PNG 导出失败，请重试。');
  }, 'image/png');
});
element('export-csv').addEventListener('click', () => {
  if (!editable()) return;
  const csv = makeCsv(countBeads(current.matrix), palettes.get(current.settings.paletteId));
  saveBlob(new Blob([csv], {type: 'text/csv;charset=utf-8'}), source.name, 'csv', '用量清单');
});

async function loadPalettes() {
  const response = await fetch('palettes.json');
  if (!response.ok) throw new Error('色卡无法读取');
  const data = await response.json();
  const mard = data.find(item => item.id === 'mard-291');
  data.unshift({
    id: 'mard-221',
    label: 'MARD 221 · 2.6 mm',
    entries: mard.entries.filter(([code]) => /^[A-HM]\d+$/.test(code)),
  });
  palettes = new Map(data.map(({id, label, entries}) => {
    const colors = entries.map(([code, hex, name = '']) => ({
      code, hex, name,
      rgb: [1, 3, 5].map(start => parseInt(hex.slice(start, start + 2), 16)),
    }));
    return [id, {label, entries: colors, colors: new Map(colors.map(color => [color.code, color]))}];
  }));
  paletteInput.replaceChildren(...data.map(item => new Option(item.label, item.id)));
  paletteInput.disabled = false;
  if (source) scheduleConversion();
}

async function loadCharacterOptions() {
  const response = await fetch('characters');
  if (!response.ok) throw new Error('角色列表无法读取');
  if (response.status === 204) {
    // Standalone preview has no access to the local character library.
    character.hidden = true;
    document.querySelector('.source-details').hidden = true;
    document.querySelector('.brand').href = '/bead-workshop/';
    document.querySelector('.studio-nav a[href="/photo-to-world/"]').remove();
    element('source-instruction').textContent = '导入图片，或试拼砖路橘 · Try the sample below';
    return;
  }
  const roles = await response.json();
  const nameCounts = new Map();
  for (const role of roles) {
    characters.set(role.id, role);
    nameCounts.set(role.name, (nameCounts.get(role.name) ?? 0) + 1);
  }
  character.append(...roles.map(({id, name}) => {
    const label = nameCounts.get(name) > 1 ? `${name}（${id}）` : name;
    return new Option(label, id);
  }));
  if (source?.role) character.value = source.role.id;
  const initial = new URLSearchParams(location.search).get('character');
  if (initial && !loadVersion) {
    characterPath.value = initial;
    loadCharacter(initial);
  }
}

updateSettingsLabels();
const staticSite = document.documentElement.hasAttribute("data-static");
const spriteToken = !staticSite && new URLSearchParams(location.hash.slice(1)).get('sprite');
if (/^[a-f0-9]{32}$/.test(spriteToken ?? '')) {
  loadImage('生成的像素素材', () => fetchBlob(
    `/result/${spriteToken}`, '找不到这张素材。它可能已过期，请回到照片生图页。',
  ));
}
loadPalettes().catch(() => status('色卡加载失败。请刷新页面重试。'));
if (!staticSite) loadCharacterOptions().catch(() => {
  character.options[0].textContent = '角色列表无法读取';
});
