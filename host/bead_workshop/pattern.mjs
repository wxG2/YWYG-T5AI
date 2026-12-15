// Each pattern is a rectangular array of rows. A cell holds a brand color code
// or null for a position with no bead.
export const MAX_EDGE = 160;

const degrees = Math.PI / 180;
const hue = (b, a) => (Math.atan2(b, a) / degrees + 360) % 360;
const linear = Array.from({length: 256}, (_, i) => {
  const v = i / 255;
  return v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4;
});

export function rgbToLab(r, g, b) {
  [r, g, b] = [linear[r], linear[g], linear[b]];
  const f = t => t > 216 / 24389 ? Math.cbrt(t) : (24389 / 27 * t + 16) / 116;
  const x = f((0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047);
  const y = f(0.2126729 * r + 0.7151522 * g + 0.0721750 * b);
  const z = f((0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883);
  return [116 * y - 16, 500 * (x - y), 200 * (y - z)];
}

// CIEDE2000 with the standard kL = kC = kH = 1. Compare squared
// distances in the matcher to avoid a square root for each candidate.
export function deltaE2000Squared([l1, a1, b1], [l2, a2, b2]) {
  const chroma = (Math.sqrt(a1 * a1 + b1 * b1) + Math.sqrt(a2 * a2 + b2 * b2)) / 2;
  const chromaRatio = (chroma / 25) ** 7;
  const correction = 1 + 0.5 * (1 - Math.sqrt(chromaRatio / (1 + chromaRatio)));
  a1 *= correction;
  a2 *= correction;
  const c1 = Math.sqrt(a1 * a1 + b1 * b1);
  const c2 = Math.sqrt(a2 * a2 + b2 * b2);
  const h1 = hue(b1, a1);
  const h2 = hue(b2, a2);
  let dh = h2 - h1;
  let meanHue = (h1 + h2) / 2;
  if (c1 === 0 || c2 === 0) {
    dh = 0;
    meanHue = h1 + h2;
  } else if (Math.abs(dh) > 180) {
    dh += dh > 0 ? -360 : 360;
    meanHue += meanHue < 180 ? 180 : -180;
  }

  const meanC = (c1 + c2) / 2;
  const meanL = (l1 + l2) / 2 - 50;
  const t = 1 - 0.17 * Math.cos((meanHue - 30) * degrees)
    + 0.24 * Math.cos(2 * meanHue * degrees)
    + 0.32 * Math.cos((3 * meanHue + 6) * degrees)
    - 0.20 * Math.cos((4 * meanHue - 63) * degrees);
  const theta = 30 * Math.exp(-(((meanHue - 275) / 25) ** 2));
  const ratio = (meanC / 25) ** 7;
  const rotation = -2 * Math.sqrt(ratio / (1 + ratio)) * Math.sin(2 * theta * degrees);
  const dl = (l2 - l1) / (1 + 0.015 * meanL * meanL / Math.sqrt(20 + meanL * meanL));
  const dc = (c2 - c1) / (1 + 0.045 * meanC);
  const dH = 2 * Math.sqrt(c1 * c2) * Math.sin(dh * degrees / 2) / (1 + 0.015 * meanC * t);
  return Math.max(0, dl * dl + dc * dc + dH * dH + rotation * dc * dH);
}

// Browser equivalent of prepare_sprite.remove_background for user uploads.
// Preserve an existing alpha channel and only remove edge-connected near-white.
export function removeBackground({data, width, height}) {
  for (let i = 3; i < data.length; i += 4) {
    if (data[i] < 255) return {data, width, height};
  }
  const pixels = new Uint8ClampedArray(data);
  const queue = new Uint32Array(width * height);
  let end = 0;

  function visit(index) {
    const i = index * 4;
    if (pixels[i + 3] === 0) return;
    const min = Math.min(pixels[i], pixels[i + 1], pixels[i + 2]);
    const max = Math.max(pixels[i], pixels[i + 1], pixels[i + 2]);
    if (min < 230 || max - min > 35) return;
    pixels[i + 3] = 0;
    queue[end++] = index;
  }

  for (let x = 0; x < width; x++) {
    visit(x);
    visit((height - 1) * width + x);
  }
  for (let y = 1; y < height - 1; y++) {
    visit(y * width);
    visit(y * width + width - 1);
  }
  for (let i = 0; i < end; i++) {
    const index = queue[i];
    const x = index % width;
    if (x > 0) visit(index - 1);
    if (x < width - 1) visit(index + 1);
    if (index >= width) visit(index - width);
    if (index < width * (height - 1)) visit(index + width);
  }
  return {data: pixels, width, height};
}

export function downsample(image, width, height, fit) {
  const output = new Uint8ClampedArray(width * height * 4);
  const scale = Math.min(width / image.width, height / image.height);
  const cols = fit ? Math.max(1, Math.round(image.width * scale)) : width;
  const rows = fit ? Math.max(1, Math.round(image.height * scale)) : height;
  const left = Math.floor((width - cols) / 2);
  const top = Math.floor((height - rows) / 2);
  const cellWidth = image.width / cols;
  const cellHeight = image.height / rows;

  for (let y = 0; y < rows; y++) {
    const y0 = y * cellHeight;
    const y1 = Math.min(image.height, (y + 1) * cellHeight);
    for (let x = 0; x < cols; x++) {
      const x0 = x * cellWidth;
      const x1 = Math.min(image.width, (x + 1) * cellWidth);
      let r = 0, g = 0, b = 0, alpha = 0;
      for (let sy = Math.floor(y0); sy < y1; sy++) {
        const dy = Math.min(sy + 1, y1) - Math.max(sy, y0);
        for (let sx = Math.floor(x0); sx < x1; sx++) {
          const dx = Math.min(sx + 1, x1) - Math.max(sx, x0);
          const i = (sy * image.width + sx) * 4;
          const weight = dx * dy * image.data[i + 3];
          alpha += weight;
          r += image.data[i] * weight;
          g += image.data[i + 1] * weight;
          b += image.data[i + 2] * weight;
        }
      }
      // Half-covered cells keep their foreground hue. Gaps stay empty.
      if (alpha < (x1 - x0) * (y1 - y0) * 127.5) continue;
      const i = ((top + y) * width + left + x) * 4;
      output[i] = r / alpha;
      output[i + 1] = g / alpha;
      output[i + 2] = b / alpha;
      output[i + 3] = 255;
    }
  }
  return output;
}

function matcher(palette) {
  const keys = new Map();
  const labs = palette.map(({rgb}, i) => {
    const [r, g, b] = rgb;
    const key = (r << 16) | (g << 8) | b;
    if (!keys.has(key)) keys.set(key, i);
    return rgbToLab(r, g, b);
  });
  const bytes = new Uint8ClampedArray(3);
  return (r, g, b) => {
    bytes[0] = r;
    bytes[1] = g;
    bytes[2] = b;
    const key = (bytes[0] << 16) | (bytes[1] << 8) | bytes[2];
    if (keys.has(key)) return keys.get(key);
    const lab = rgbToLab(...bytes);
    let best = 0;
    let distance = Infinity;
    for (let i = 0; i < labs.length; i++) {
      const next = deltaE2000Squared(lab, labs[i]);
      if (next < distance) {
        best = i;
        distance = next;
      }
    }
    keys.set(key, best);
    return best;
  };
}

export function convert(image, palette, {width, height, fit, limit, dither}) {
  const samples = downsample(image, width, height, fit);
  const matrix = Array.from({length: height}, () => Array(width).fill(null));
  let match = matcher(palette);

  if (limit && limit < palette.length) {
    const usage = palette.map((_, index) => ({index, count: 0}));
    for (let i = 0; i < samples.length; i += 4) {
      if (samples[i + 3]) usage[match(samples[i], samples[i + 1], samples[i + 2])].count++;
    }
    usage.sort((a, b) => b.count - a.count || a.index - b.index);
    palette = usage.slice(0, limit).map(({index}) => palette[index]);
    match = matcher(palette);
  }

  const working = dither ? Float32Array.from(samples) : samples;
  const spread = (x, y, error, weight) => {
    if (x < 0 || x >= width || y >= height) return;
    const i = (y * width + x) * 4;
    if (!samples[i + 3]) return;
    for (let c = 0; c < 3; c++) working[i + c] += error[c] * weight / 16;
  };

  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const i = (y * width + x) * 4;
      if (!samples[i + 3]) continue;
      const r = Math.min(255, Math.max(0, working[i]));
      const g = Math.min(255, Math.max(0, working[i + 1]));
      const b = Math.min(255, Math.max(0, working[i + 2]));
      const color = palette[match(r, g, b)];
      matrix[y][x] = color.code;
      if (dither) {
        const error = [r - color.rgb[0], g - color.rgb[1], b - color.rgb[2]];
        spread(x + 1, y, error, 7);
        spread(x - 1, y + 1, error, 3);
        spread(x, y + 1, error, 5);
        spread(x + 1, y + 1, error, 1);
      }
    }
  }
  return matrix;
}

export function countBeads(matrix) {
  const counts = new Map();
  for (const row of matrix) {
    for (const code of row) {
      if (code !== null) counts.set(code, (counts.get(code) ?? 0) + 1);
    }
  }
  return [...counts].sort(([a, an], [b, bn]) => bn - an || a.localeCompare(b, 'en', {numeric: true}));
}

export function replaceColor(matrix, from, to) {
  return matrix.map(row => row.map(code => code === from ? to : code));
}
