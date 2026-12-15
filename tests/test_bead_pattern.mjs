import assert from 'node:assert/strict';
import {test} from 'node:test';
import {convert, countBeads, deltaE2000Squared, downsample, removeBackground, replaceColor}
  from '../host/bead_workshop/pattern.mjs';

const rgba = (width, rows) => ({
  data: new Uint8ClampedArray(rows.flat()),
  width,
  height: rows.length / width,
});

const rgb = (r, g, b) => [r, g, b, 255];
const palette = [
  {code: 'K', rgb: [0, 0, 0]},
  {code: 'W', rgb: [255, 255, 255]},
  {code: 'R', rgb: [255, 0, 0]},
];
const options = {width: 3, height: 2, fit: true, limit: null, dither: false};

test('CIEDE2000 follows published reference values at zero chroma and the hue boundary', () => {
  const cases = [
    [[50, 2.6772, -79.7751], [50, 0, -82.7485], 2.0425],
    [[50, 0, 0], [50, -1, 2], 2.3669],
    [[50, 2.49, -.001], [50, -2.49, .0009], 7.1792],
    [[50, 2.49, -.001], [50, -2.49, .0011], 7.2195],
  ];
  for (const [left, right, expected] of cases) {
    assert.ok(Math.abs(Math.sqrt(deltaE2000Squared(left, right)) - expected) < .00005);
  }
});

test('area sampling weights partial pixels and ignores transparent color', () => {
  const image = rgba(3, [rgb(0, 0, 0), rgb(90, 90, 90), rgb(180, 180, 180)]);
  assert.deepEqual([...downsample(image, 2, 1, false)], [30, 30, 30, 255, 150, 150, 150, 255]);

  const edge = rgba(2, [rgb(180, 60, 40), [255, 255, 255, 0]]);
  assert.deepEqual([...downsample(edge, 1, 1, false)], [180, 60, 40, 255]);
  assert.deepEqual([...downsample(edge, 2, 3, true)], [
    0, 0, 0, 0, 0, 0, 0, 0,
    180, 60, 40, 255, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
  ]);
});

test('background removal keeps enclosed white and respects existing alpha', () => {
  const w = rgb(255, 255, 255);
  const k = rgb(0, 0, 0);
  const image = rgba(5, [w,w,w,w,w, w,k,k,k,w, w,k,w,k,w, w,k,k,k,w, w,w,w,w,w]);
  const foreground = removeBackground(image);
  assert.equal(foreground.data[3], 0);
  assert.equal(foreground.data[12 * 4 + 3], 255);
  assert.strictEqual(removeBackground(foreground).data, foreground.data);
  assert.equal(image.data[3], 255);
});

test('color caps and Floyd–Steinberg preserve blank cells and counts follow replacements', () => {
  const blank = [0, 0, 0, 0];
  const first = rgba(3, [rgb(0, 0, 0), rgb(255, 255, 255), rgb(255, 0, 0),
    rgb(0, 0, 0), rgb(255, 255, 255), blank]);
  assert.deepEqual(convert(first, palette, options), [['K', 'W', 'R'], ['K', 'W', null]]);
  const limited = convert(first, palette, {...options, limit: 2, dither: true});
  assert.equal(limited[1][2], null);
  assert.deepEqual(countBeads(replaceColor(limited, 'W', 'K')), [['K', 5]]);
  assert.equal(countBeads(limited).length, 2);

  const gray = rgb(135, 135, 135);
  const gradient = rgba(3, [gray, gray, gray, gray, blank, gray]);
  const plain = convert(gradient, palette.slice(0, 2), options);
  const dithered = convert(gradient, palette.slice(0, 2), {...options, dither: true});
  assert.notDeepEqual(dithered, plain);
  assert.equal(dithered[1][1], null);
});
