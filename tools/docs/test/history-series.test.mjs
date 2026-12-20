import assert from 'node:assert/strict';
import test from 'node:test';
import {rowsFor, timeline, trendsFor} from '../src/history-series.mjs';

test('changed locale and kernel stay visible alongside the same executable and run load', () => {
  const data = {values: {w: {m: [1, 2]}}};
  const points = ['old', 'new'].map((series, index) => ({
    index, data, binary: 'same', load1: 1 + index,
    config: {series, kernel: series, locale: {LANG: series}},
  }));
  const [first, last] = rowsFor(points, 'w', 'm');
  assert.equal(last.change, 'kernel, locale');
  assert.equal(first.binary, last.binary);
  assert.equal(last.load1, 2);
});

test('interleaved configurations retain sample identity and missing metrics stay missing', () => {
  const part = (series, dates, values, spreads = {}, ranges = {}) => ({
    config: {trend: 'setup', series, compiler: series, count: dates.length, last: dates.at(-1)},
    data: {points: dates.map(date => ({date, id: date})), values, spreads, ranges},
  });
  const parts = [part('new', ['2026-11-02'], {full: {p95: {0: 3}}, added: {p95: {0: 4}}}),
    part('old', ['2026-11-01', '2026-11-03'], {full: {p95: {0: 1, 1: 2}}},
      {full: {p95: {1: [1.5, 2.5]}}}, {full: {p95: {0: [1, 1], 1: [0, 4]}}})];
  const [trend] = trendsFor(parts.map(p => p.config));
  assert.deepEqual([trend.count, trend.last], [3, '2026-11-03']);
  const {points, metrics} = timeline(parts);
  assert.deepEqual([...metrics.get('added')], ['p95']);
  const rows = rowsFor(points, 'full', 'p95');
  assert.deepEqual(rows.map(r => [r.value, r.change]), [[1, undefined], [3, 'Rust'], [2, 'Rust']]);
  assert.deepEqual(rows[2].spread, [1.5, 2.5]);
  assert.deepEqual(rows.map(r => r.range), [[1, 1], undefined, [0, 4]]);
  assert.deepEqual(rows.map(r => r.candle), [
    {open: 1, close: 1, low: 1, high: 1}, {open: 1, close: 3, low: 1, high: 3},
    {open: 3, close: 2, low: 0, high: 4},
  ]);
  assert.deepEqual(rowsFor(points, 'added', 'p95').map(r => r.value), [undefined, 4, undefined]);
});

test('missing observations break the candle sequence; zero is a real close', () => {
  const data = {values: {w: {m: {0: 5, 1: 0, 2: 6, 4: 2}}}, ranges: {w: {m: {1: [0, 1], 2: [5, 7]}}}};
  const points = Array.from({length: 5}, (_, index) => ({index, data, config: {series: 's'}}));
  assert.deepEqual(rowsFor(points, 'w', 'm').map(r => r.candle), [
    {open: 5, close: 5, low: 5, high: 5}, {open: 5, close: 0, low: 0, high: 5},
    {open: 0, close: 6, low: 0, high: 7}, null, {open: 2, close: 2, low: 2, high: 2},
  ]);
});
