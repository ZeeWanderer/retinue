import {plot, dot, text, tip, pointerX, ruleX} from '@observablehq/plot';
import {rowsFor, timeline, trendsFor} from './history-series.mjs';
import {sessionRows} from './history-table.js';

const panel = document.querySelector('#history');
const control = (name) => panel.querySelector(`select[name="${name}"]`);
const [suite, group, workload, metric, axis, reference, configuration] =
  ['suite', 'series', 'workload', 'metric', 'axis', 'reference', 'configuration'].map(control);
const status = panel.querySelector('[role=status]'),
  chart = panel.querySelector('.plot'),
  reading = panel.querySelector('.reading');
const base = new URL(panel.dataset.index, location.href);
const initial = new URLSearchParams(location.search);
const format = new Intl.NumberFormat(undefined, {maximumSignificantDigits: 6});
const options = (select, pairs) =>
  select.replaceChildren(...pairs.map(([value, label]) => new Option(label, value)));
const utc = (date) => date.slice(0, 19).replace('T', ' ');
const label = (key) =>
  ({
    frame_p50_ms: 'Median frame time',
    frame_p95_ms: '95th percentile frame time',
    frame_max_ms: 'Longest frame',
    frame_mean_ms: 'Mean frame time',
  })[key] ?? key.replaceAll('_', ' ');
const unit = (key) =>
  key.split('_').includes('ms') ? 'ms' : key.endsWith('_kib') ? 'KiB' : key.split('_').includes('bytes') ? 'bytes' : '';
const get = async (url) => {
  const r = await fetch(url);
  if (!r.ok) throw Error('HTTP ' + r.status);
  return r.json();
};
let index,
  trends,
  series,
  points,
  values,
  revision = 0,
  chosen,
  chartRows,
  chartWidth;
const pretty = (n) => format.format(n) + (unit(metric.value) ? ' ' + unit(metric.value) : '');
const interval = (pair) => pair ? pair.map(pretty).join(' – ') : 'Not available';
const quote = ({open, high, low, close}) =>
  'Open ' + pretty(open) + ' · High ' + pretty(high) + ' · Low ' + pretty(low) + ' · Close ' + pretty(close);
const sourceLabel = d => (d.version ? 'v' + d.version + ' · ' : '') + d.revision.slice(0, 8);
const detail = (d) =>
  'Session ' +
  d.ordinal +
  ' · ' + quote(d.candle) +
  ' · ' +
  utc(d.date) +
  ' UTC · ' +
  d.runs +
  ' runs · min–max: ' + interval(d.range) + ' · middle 50%: ' + interval(d.spread) + ' · ' +
  sourceLabel(d) +
  ' · binary ' +
  (d.binary?.slice(0, 8) ?? 'unknown') +
  (d.load1 != null ? ' · 1 min load: ' + d.load1.toFixed(2) : '') +
  (d.change ? ' · Configuration changed: ' + d.change : '');
function graph(rows) {
  const valid = rows.filter((d) => d.value != null),
    timed = axis.value === 'time';
  const width = Math.max(260, Math.round(chart.getBoundingClientRect().width));
  const x = timed ? 'at' : 'ordinal',
    indices = valid.map((d) => d.ordinal);
  const ticks = Math.max(2, Math.floor((width - 85) / 70));
  const mark = {x, y: 'value'};
  const shortDates = +rows.at(-1).at - +rows[0].at < 86400000;
  const xAxis = timed
    ? {
        type: 'utc',
        ticks,
        label: 'Measurement time (UTC)',
        tickFormat: shortDates ? '%H:%M:%S' : '%b %d',
      }
    : {
        type: 'point',
        domain: rows.map((d) => d.ordinal),
        ticks: indices.filter((_, i) => i % Math.ceil(valid.length / ticks) === 0),
        label: 'Session (chronological order)',
      };
  const stride = Math.max(1, Math.ceil(valid.length / Math.max(1, Math.floor((width - 85) / 100))));
  const labels = timed ? [] : valid.filter((_, i) => (valid.length - 1 - i) % stride === 0);
  const bodyWidth = Math.max(2, Math.min(16, (width - 85) / rows.length * 0.6));
  const closeTick = {draw(path) {
    path.moveTo(-bodyWidth / 2 - 2, 0);
    path.lineTo(bodyWidth / 2 + 2, 0);
  }};
  const direction = {value: ({candle: c}) => c.close > c.open ? 'var(--sl-color-green-high)'
    : c.close < c.open ? 'var(--sl-color-red-high)' : 'currentColor', scale: null};
  const svg = plot({
    width,
    height: 230,
    marginLeft: 60,
    marginRight: 25,
    marginTop: 30,
    marginBottom: 46,
    style: {background: 'transparent', fontFamily: 'inherit', fontSize: '12px'},
    ariaLabel: label(metric.value) + ' by session',
    x: xAxis,
    y: {grid: true, nice: true, label: unit(metric.value) || label(metric.value)},
    marks: [
      ruleX(valid.filter((d) => d.change), {x, stroke: 'var(--sl-color-gray-3)',
        strokeDasharray: '3,5', ariaLabel: (d) => 'Session ' + d.ordinal + ': changed ' + d.change}),
      ruleX(valid.filter(({candle: c}) => c.high > c.low), {x, y1: d => d.candle.low, y2: d => d.candle.high,
        stroke: direction, className: 'candle-wicks'}),
      ruleX(valid.filter(({candle: c}) => c.open !== c.close), {x, y1: d => d.candle.open, y2: d => d.candle.close,
        stroke: direction, strokeWidth: bodyWidth, className: 'candle-bodies'}),
      dot(valid, {...mark, symbol: closeTick, stroke: direction, strokeWidth: 2, className: 'candle-closes'}),
      text(labels, {x, y: d => d.candle.high, text: (d) => pretty(d.value), dy: -10,
        fill: 'currentColor', stroke: 'var(--sl-color-bg)', strokeWidth: 5, paintOrder: 'stroke',
      }),
      dot(valid, {...mark, r: Math.max(8, bodyWidth / 2), fill: 'transparent', className: 'candle-controls'}),
      tip(
        valid,
        pointerX({
          ...mark,
          title: d=>'Session '+d.ordinal+'\n'+quote(d.candle).replaceAll(' · ', '\n')+
            '\n'+utc(d.date)+' UTC · '+d.runs+' runs\n'+
            sourceLabel(d)+'\nBinary '+(d.binary?.slice(0,8)??'unknown'),
          fill: 'var(--sl-color-bg)',
          stroke: 'currentColor',
          maxRadius: Infinity,
        }),
      ),
    ],
  });
  chart.replaceChildren(svg);
  const dots = [...svg.querySelectorAll('.candle-controls circle')];
  const show = (d) => {
    chosen = d.id;
    reading.textContent = detail(d);
  };
  for (const [i, circle] of dots.entries()) {
    const d = valid[i];
    circle.setAttribute('tabindex', '0');
    circle.setAttribute('role', 'button');
    circle.setAttribute('aria-label', detail(d));
    circle.addEventListener('focus', () => show(d));
    circle.addEventListener('click', () => show(d));
    circle.addEventListener('keydown', (e) => {
      if (['ArrowRight', 'ArrowLeft', 'Home', 'End', 'Enter', ' '].includes(e.key)) {
        e.preventDefault();
        const next = {
          ArrowRight: Math.min(i + 1, dots.length - 1),
          ArrowLeft: Math.max(i - 1, 0),
          Home: 0,
          End: dots.length - 1,
        }[e.key];
        if (next != null) dots[next].focus();
        else show(d);
      }
    });
  }
  svg.addEventListener('input', () => {
    if (svg.value) show(svg.value);
  });
  if (valid.length) show(valid.find((d) => d.id === chosen) ?? valid.at(-1));
  chartWidth = width;
}

function draw() {
  const rows = rowsFor(points, workload.value, metric.value);
  chartRows = rows;
  panel.querySelector('#metric-heading').textContent = label(metric.value);
  graph(rows);
  let previous;
  const fixed = rows.find((r) => r.id === reference.value);
  const rendered = [];
  for (const d of rows) {
    if (d.value == null) {
      previous = undefined;
      continue;
    }
    const ref = fixed ?? previous;
    let change = '—', percent;
    if (ref?.id === d.id) change = 'Reference';
    else if (ref?.value != null) {
      const delta = d.value - ref.value;
      change = (delta > 0 ? '+' : '') + pretty(delta);
      if (ref.value !== 0) {
        const pct = 100 * delta / Math.abs(ref.value);
        percent = (pct > 0 ? '+' : '') + pct.toFixed(1) + '%';
      }
    }
    const sameBinary = ref?.value != null && d.id !== ref.id && d.binary && d.binary === ref.binary;
    rendered.push(sessionRows(d, {median: pretty(d.value), spread: interval(d.spread), range: interval(d.range), change, percent, sameBinary,
      timestamp: utc(d.date), commitURL: panel.dataset.repository + '/commit/' + d.revision,
      recordURL: new URL('records/' + d.id + '.json', base)}));
    previous = d;
  }
  panel.querySelector('tbody').replaceChildren(...rendered.reverse().flat());
  const bins = new Set(rows.filter((d) => d.value != null && d.binary).map((d) => d.binary));
  for (const select of [suite, group, configuration, workload, metric])
    select.title = select.selectedOptions[0]?.textContent ?? '';
  status.textContent =
    workload.title + ' · ' +
    rendered.length +
    ' measured session' +
    (rendered.length !== 1 ? 's' : '') +
    (bins.size ? ' · ' + bins.size + ' distinct ' + (bins.size === 1 ? 'binary' : 'binaries') : '') +
    ' · ' +
    series.cpu;
  const locationURL = new URL(location.href);
  for (const select of [suite, group, configuration, workload, metric, axis, reference])
    locationURL.searchParams.set(select.name, select.value);
  history.replaceState(null, '', locationURL);
}
function cases(preferred) {
  const names = [...values.get(workload.value)].sort();
  options(
    metric,
    names.map((k) => [k, label(k)]),
  );
  metric.value = names.includes(preferred)
    ? preferred
    : names.includes('frame_p50_ms')
      ? 'frame_p50_ms'
      : names[0];
  draw();
}
async function loadSeries(requested) {
  const seq = ++revision,
    s = trends.find((s) => s.series === group.value);
  values = null;
  chosen = null;
  chart.replaceChildren();
  panel.querySelector('tbody').replaceChildren();
  reading.textContent = '';
  status.textContent = 'Loading measurements…';
  panel.querySelector('.suite-description').textContent = (s.legacy
    ? 'Legacy Rust measurement. Its input trace and timing boundary are not interchangeable with C++ results. '
    : '') + (s.description ?? '');
  workload.disabled = metric.disabled = reference.disabled = true;
  try {
    const members = s.members.filter(c => configuration.value === 'all' || c.series === configuration.value);
    const parts = await Promise.all(members.map(async config =>
      ({config, data: await get(new URL(config.series + '.json', base))})));
    if (seq !== revision) return;
    series = s;
    ({points, metrics: values} = timeline(parts));
    options(reference, [['previous', 'Previous session'], ...points.map((p, i) =>
      [p.id, '#' + (i + 1) + ' · ' + sourceLabel(p) +
        (p.id === p.config.baseline ? ' · accepted baseline' : '')])]);
    const preferred = requested?.get('reference') ?? 'previous';
    if ([...reference.options].some(o => o.value === preferred)) reference.value = preferred;
    const names = [...values.keys()].sort();
    options(
      workload,
      names.map((k) => [k, s.legacy ? k : k.replace(
        /^case="([^"]+)"\/width=(\d+)\/height=(\d+)\/scale=(\d+)\/mode=\d+$/, '$1 · $2×$3 · $4%')]),
    );
    if (s.suite === 'desktop-frames') {
      const foundry = names.find(k => k.startsWith('case="foundry"/'));
      if (foundry) workload.value = foundry;
    }
    if (names.includes(requested?.get('workload'))) workload.value = requested.get('workload');
    workload.disabled = metric.disabled = reference.disabled = false;
    cases(requested?.get('metric'));
  } catch (e) {
    if (seq === revision) status.textContent = 'Could not load measurements: ' + e.message;
  }
}
function configurations(requested) {
  const {members} = trends.find(s => s.series === group.value);
  options(configuration, [['all', 'All configurations'], ...members.map(c => [c.series,
    [(c.compiler ?? c.nativeCompiler)?.split(' (')[0], c.last.slice(0, 10), c.series.slice(0, 8)].filter(Boolean).join(' · ')])]);
  const preferred = requested?.get('configuration') ?? requested?.get('series');
  if (members.some(c => c.series === preferred)) configuration.value = preferred;
  configuration.disabled = members.length === 1;
  loadSeries(requested);
}
function groups(requested) {
  trends = trendsFor(index.filter((s) => s.suite === suite.value));
  options(
    group,
    trends.map((s) => [
      s.series,
      [
        s.host,
        'workload v' + s.workload,
        s.threads && s.threads + ' threads',
        s.hz && s.hz + ' Hz',
        s.buffers && s.buffers + ' buffers',
        (!s.legacy || s.adapter === 'overlay' || s.adapter === 'quality') && s.samples && s.samples + ' samples',
        s.count + (s.count === 1 ? ' session' : ' sessions'),
      ]
        .filter(Boolean)
        .join(' · '),
    ]),
  );
  const preferred = trends.find(s => s.series === requested?.get('series') ||
    s.members.some(c => c.series === requested?.get('series')));
  if (preferred) group.value = preferred.series;
  configurations(requested);
}
try {
  index = await get(base);
  if (!index.length) throw Error('No archived measurements');
  const suites = [...new Map(index.map(s => [s.suite, s])).values()]
    .sort((a, b) => Number(a.legacy) - Number(b.legacy) || a.suite.localeCompare(b.suite));
  options(suite, suites.map(s => [s.suite, (s.legacy ? 'Legacy Rust' : 'C++') + ' · ' + s.suite]));
  suite.value =
    index.find((s) => [s.series, s.trend].includes(initial.get('series')))?.suite ??
    suites.find(s => s.suite === initial.get('suite'))?.suite ?? suites[0].suite;
  if (initial.get('axis') === 'time') axis.value = 'time';
  groups(initial);
  suite.onchange = () => groups();
  group.onchange = () => configurations();
  configuration.onchange = () => loadSeries(new URLSearchParams(location.search));
  workload.onchange = () => cases(metric.value);
  metric.onchange = axis.onchange = reference.onchange = () => {
    if (values) draw();
  };
  new ResizeObserver(() => {
    if (values && Math.round(chart.getBoundingClientRect().width) !== chartWidth) graph(chartRows);
  }).observe(chart);
} catch (e) {
  status.textContent = 'Could not load measurements: ' + e.message;
}
