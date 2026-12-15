function inkFor([r, g, b]) {
  const linear = value => {
    value /= 255;
    return value <= .04045 ? value / 12.92 : ((value + .055) / 1.055) ** 2.4;
  };
  const luminance = .2126 * linear(r) + .7152 * linear(g) + .0722 * linear(b);
  return luminance > .18 ? '#171921' : '#fff';
}

export function drawBoard(ctx, matrix, colors, unit, {grid, codes, highlight, cursor}) {
  const width = matrix[0].length;
  const height = matrix.length;
  ctx.fillStyle = '#fffefa';
  ctx.fillRect(0, 0, width * unit, height * unit);
  const showCodes = codes && unit >= 14;
  ctx.font = `600 ${Math.min(13, unit * .38)}px system-ui, sans-serif`;
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';

  matrix.forEach((row, y) => row.forEach((code, x) => {
    if (code === null) return;
    const color = colors.get(code);
    ctx.globalAlpha = highlight && code !== highlight ? .23 : 1;
    ctx.fillStyle = color.hex;
    ctx.fillRect(x * unit, y * unit, unit, unit);
    if (showCodes) {
      ctx.fillStyle = inkFor(color.rgb);
      ctx.fillText(code, (x + .5) * unit, (y + .53) * unit, unit - 3);
    }
  }));
  ctx.globalAlpha = 1;

  if (grid && unit >= 2) {
    const drawLines = (step, opacity, lineWidth) => {
      ctx.strokeStyle = `rgba(36, 33, 41, ${opacity})`;
      ctx.lineWidth = lineWidth;
      ctx.beginPath();
      for (let x = 0; x <= width; x += step) {
        ctx.moveTo(x * unit, 0);
        ctx.lineTo(x * unit, height * unit);
      }
      for (let y = 0; y <= height; y += step) {
        ctx.moveTo(0, y * unit);
        ctx.lineTo(width * unit, y * unit);
      }
      ctx.stroke();
    };
    drawLines(1, .21, .7);
    drawLines(10, .5, 1.1);
  }

  if (cursor) {
    const [x, y] = cursor;
    ctx.strokeStyle = '#fff';
    ctx.lineWidth = 3;
    ctx.strokeRect(x * unit + 1, y * unit + 1, unit - 2, unit - 2);
    ctx.strokeStyle = '#245c57';
    ctx.lineWidth = 1.5;
    ctx.strokeRect(x * unit + 1, y * unit + 1, unit - 2, unit - 2);
  }
}

export function renderPattern(matrix, palette) {
  const cols = matrix[0].length;
  const rows = matrix.length;
  const margin = 38;
  const unit = Math.min(30, Math.floor((3900 - 2 * margin) / Math.max(cols, rows)));
  const width = cols * unit;
  const height = rows * unit;
  const canvas = document.createElement('canvas');
  canvas.width = width + 2 * margin;
  canvas.height = height + 2 * margin;
  const ctx = canvas.getContext('2d');
  ctx.fillStyle = '#fffefa';
  ctx.fillRect(0, 0, canvas.width, canvas.height);
  ctx.save();
  ctx.translate(margin, margin);
  drawBoard(ctx, matrix, palette.colors, unit, {grid: true, codes: true});
  ctx.restore();
  ctx.strokeStyle = '#4d4a4e';
  ctx.strokeRect(margin, margin, width, height);

  ctx.fillStyle = '#22243a';
  ctx.font = '12px system-ui, sans-serif';
  ctx.textAlign = 'center';
  ctx.textBaseline = 'middle';
  for (let x = 1; x <= cols; x++) {
    if (x !== 1 && x !== cols && x % 5 !== 0) continue;
    const center = margin + (x - .5) * unit;
    ctx.fillText(x, center, margin - 10);
    ctx.fillText(x, center, margin + height + 11);
  }
  for (let y = 1; y <= rows; y++) {
    if (y !== 1 && y !== rows && y % 5 !== 0) continue;
    const center = margin + (y - .5) * unit;
    ctx.fillText(y, margin - 15, center);
    ctx.fillText(y, margin + width + 15, center);
  }
  ctx.textAlign = 'left';
  ctx.fillText(`YWYG · ${palette.label} · ${cols} × ${rows}`, 8, 11, canvas.width - 16);
  return canvas;
}

export function makeCsv(counts, palette) {
  const quote = value => '"' + String(value).replaceAll('"', '""') + '"';
  const header = ['品牌色卡', '色号', '颜色名称', 'HEX', '用量（颗）'];
  const rows = counts.map(([code, count]) => {
    const color = palette.colors.get(code);
    return [palette.label, code, color.name, color.hex, count];
  });
  return '\uFEFF' + [header, ...rows].map(row => row.map(quote).join(',')).join('\r\n') + '\r\n';
}
