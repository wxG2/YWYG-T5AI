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
  const scale = Math.min(width / image.width, height / image.height);
  const cols = fit ? Math.max(1, Math.round(image.width * scale)) : width;
  const rows = fit ? Math.max(1, Math.round(image.height * scale)) : height;
  const area = sampleCells(image, width, height, cols, rows);
  // One Cauchy reweighting step around each area mean (RGB scale 80).
  // Preserve coverage from the first pass. Avoid reweighting small footprints.
  if (image.width < 2 * cols || image.height < 2 * rows) return area;
  return sampleCells(image, width, height, cols, rows, area);
}

function sampleCells(image, width, height, cols, rows, guide) {
  const output = new Uint8ClampedArray(width * height * 4);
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
      const cell = ((top + y) * width + left + x) * 4;
      if (guide && !guide[cell + 3]) continue;
      let r = 0, g = 0, b = 0, alpha = 0;
      for (let sy = Math.floor(y0); sy < y1; sy++) {
        const dy = Math.min(sy + 1, y1) - Math.max(sy, y0);
        for (let sx = Math.floor(x0); sx < x1; sx++) {
          const dx = Math.min(sx + 1, x1) - Math.max(sx, x0);
          const i = (sy * image.width + sx) * 4;
          let weight = dx * dy * image.data[i + 3];
          if (guide) {
            const dr = image.data[i] - guide[cell];
            const dg = image.data[i + 1] - guide[cell + 1];
            const db = image.data[i + 2] - guide[cell + 2];
            weight /= 1 + (dr * dr + dg * dg + db * db) / (80 * 80);
          }
          alpha += weight;
          r += image.data[i] * weight;
          g += image.data[i + 1] * weight;
          b += image.data[i + 2] * weight;
        }
      }
      // Half-covered cells keep their foreground hue. Gaps stay empty.
      if (!guide && alpha < (x1 - x0) * (y1 - y0) * 127.5) continue;
      output[cell] = r / alpha;
      output[cell + 1] = g / alpha;
      output[cell + 2] = b / alpha;
      output[cell + 3] = 255;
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

// Four-neighbour Laplacian. Missing neighbours inherit the centre colour,
// so padding does not turn a flat silhouette into a high-contrast feature.
function detailMap(samples, width) {
  const detail = new Float32Array(samples.length / 4);
  for (let p = 0; p < detail.length; p++) {
    const i = p * 4;
    if (!samples[i + 3]) continue;
    const x = p % width;
    let peak = 0;
    for (let c = 0; c < 3; c++) {
      const centre = samples[i + c];
      let response = 0;
      for (const j of [i - width * 4, i + width * 4, x ? i - 4 : i, x < width - 1 ? i + 4 : i]) {
        if (samples[j + 3]) response += centre - samples[j + c];
      }
      peak = Math.max(peak, Math.abs(response));
    }
    detail[p] = Math.min(1, peak / 512);
  }
  return detail;
}

// Greedy weighted k-medoids (PAM BUILD). Bin by the nearest brand colour
// first, bounding the distance table by the palette size, not the image size.
function selectColors(samples, palette, match, detail, limit) {
  const weights = new Float64Array(palette.length);
  for (let i = 0; i < samples.length; i += 4) {
    if (samples[i + 3]) weights[match(samples[i], samples[i + 1], samples[i + 2])] += 1 + 4 * detail[i / 4];
  }
  const used = palette.map((_, i) => i).filter(i => weights[i]);
  if (used.length <= limit) return used.map(i => palette[i]);
  const labs = used.map(i => rgbToLab(...palette[i].rgb));
  const distances = labs.map(a => labs.map(b => Math.sqrt(deltaE2000Squared(a, b))));
  const nearest = new Float64Array(used.length).fill(Infinity);
  const selected = [];
  while (selected.length < limit) {
    let best = -1, cost = Infinity;
    for (let i = 0; i < used.length; i++) {
      if (!nearest[i]) continue;
      let total = 0;
      for (let j = 0; j < used.length; j++) {
        total += weights[used[j]] * Math.min(nearest[j], distances[i][j]);
      }
      if (total < cost) {
        cost = total;
        best = i;
      }
    }
    if (best < 0) break;
    selected.push(best);
    for (let j = 0; j < used.length; j++) nearest[j] = Math.min(nearest[j], distances[best][j]);
  }
  // Refine once within each cluster: early greedy choices can become
  // poor representatives once later medoids split off part of a cluster.
  const clusters = new Map(selected.map(i => [i, []]));
  for (let j = 0; j < used.length; j++) {
    const owner = selected.find(i => distances[i][j] === nearest[j]);
    clusters.get(owner).push(j);
  }
  return selected.map(i => {
    const group = clusters.get(i);
    const cost = k => group.reduce((sum, j) => sum + weights[used[j]] * distances[k][j], 0);
    const medoid = group.reduce((a, b) => cost(b) < cost(a) ? b : a, i);
    return palette[used[medoid]];
  });
}

// Single synchronous 3x3 majority pass. Never erase a line, a hole, or
// a contrasting dot. Dithered patterns need their isolated colours.
function cleanSpecks(matrix, palette, detail) {
  const labs = new Map(palette.map(color => [color.code, rgbToLab(...color.rgb)]));
  return matrix.map((row, y) => row.map((code, x) => {
    if (code === null || detail[y * row.length + x] > 0.25) return code;
    const counts = new Map();
    for (let dy = -1; dy <= 1; dy++) {
      for (let dx = -1; dx <= 1; dx++) {
        if (!dx && !dy) continue;
        const other = matrix[y + dy]?.[x + dx];
        if (other == null || other === code) return code;
        counts.set(other, (counts.get(other) ?? 0) + 1);
      }
    }
    for (const [other, count] of counts) {
      if (count >= 6 && deltaE2000Squared(labs.get(code), labs.get(other)) <= 36) return other;
    }
    return code;
  }));
}

export function convert(image, palette, {width, height, fit, limit, dither}) {
  const samples = downsample(image, width, height, fit);
  const matrix = Array.from({length: height}, () => Array(width).fill(null));
  let match = matcher(palette);

  const detail = detailMap(samples, width);
  if (limit && limit < palette.length) {
    palette = selectColors(samples, palette, match, detail, limit);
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
  const reduced = image.width > width || image.height > height;
  return reduced && !dither ? cleanSpecks(matrix, palette, detail) : matrix;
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
