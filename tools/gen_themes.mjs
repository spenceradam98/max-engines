// Builds the shared MAX theme library from MAX Tracker's src/lib/theme.js (resolved exactly as its applyTheme() does)
// plus themes/extra-themes.json (MaxSample's and the plugins' own looks) and themes/reapack-hub-themes.json (the VSTs
// project's ReaPack themes: Control Hub, Sample Browser, Automation Lab, MAX49 Bridge):
//   themes/max-themes.json      every theme, every colour resolved: the one file all MAX apps, plugins and firmware read
//   themes/MaxThemes.inc        the same table as C++ initialisers for maxthemes::Theme (themes/MaxThemes.h)
//   themes/reapack/MAX_themes.lua  every theme in the ReaPack scripts' own format (body / lcd / key ...), ready to append
//                                  to their themes list
// Usage: node tools/gen_themes.mjs <max-tracker>/src/lib/theme.js
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
if (!process.argv[2]) { console.error('usage: node tools/gen_themes.mjs <max-tracker>/src/lib/theme.js'); process.exit(1); }
// theme.js keeps its CSS-variable resolver private; expose it so the colours match the tracker exactly.
// Its import of sharedThemes.js (this script's own output) is left out: only the tracker's own themes are read.
const code = readFileSync(process.argv[2], 'utf8')
  .replace(/^import \{[^}]*\} from '\.\/sharedThemes\.js';$/m, 'const SHARED_THEMES = [], SHARED_THEME_PAGE_NAMES = {};')
  + '\nexport { uiVars as __uiVars };\n';
const { THEMES, mix, __uiVars, themePage } = await import('data:text/javascript;base64,' + Buffer.from(code).toString('base64'));

const hex = (h) => { const s = String(h).trim().replace('#', '').toLowerCase(); return '#' + (s.length === 3 ? s.split('').map((c) => c + c).join('') : s); };
// Named families only (generic CSS keywords dropped); an app uses the first one installed.
const families = (f) => (f || '').split(',').map((x) => x.trim().replace(/['"]/g, ''))
  .filter((x) => x && !/^(ui-monospace|monospace|system-ui|sans-serif|serif|cursive|fantasy|SFMono-Regular)$/.test(x));
const isMono = (f) => !f || (/monospace/.test(f) && !/sans-serif/.test(f));
const COLS = ['bg', 'panel', 'line', 'deep', 'accent', 'accent2', 'btnBg', 'btnFg', 'btnLine', 'onBg', 'onFg', 'hdrBg', 'hdrFg',
  'statusBg', 'statusFg', 'keyBg', 'keyIn', 'keyFg', 'faderBg', 'grip'];

function resolve(t, extra = {}) {
  const v = __uiVars(t.ui ? t : { ui: {} }, t.bg, t.accent, t.accent2);
  const u = t.ui || {};
  const r = {
    id: t.id, name: t.name, page: themePage(t), source: extra.source || (t.mini ? 'tracker-mini' : 'tracker'),
    bg: hex(t.bg), panel: hex(mix(t.bg, '#000000', 0.28)), line: hex(mix(t.bg, '#ffffff', 0.1)), deep: hex(mix(t.bg, '#000000', 0.55)),
    accent: hex(t.accent), accent2: hex(t.accent2),
    btnBg: hex(v['--ui-btn-bg']), btnFg: hex(v['--ui-btn-fg']), btnLine: hex(v['--ui-btn-line']), onBg: hex(v['--ui-btn-on-bg']),
    onFg: hex(v['--ui-btn-on-fg']), hdrBg: hex(v['--ui-hdr-bg']), hdrFg: hex(v['--ui-hdr-fg']), statusBg: hex(v['--ui-status-bg']),
    statusFg: hex(v['--ui-status-fg']), keyBg: hex(v['--ui-key-bg']), keyIn: hex(v['--ui-key-in']), keyFg: hex(v['--ui-key-fg']),
    faderBg: hex(v['--ui-fader-bg']), grip: hex(v['--ui-grip']),
    pads: [1, 2, 3, 4].map((i) => hex(v['--ui-pad' + i])), leds: [1, 2, 3].map((i) => hex(v['--ui-led' + i])),
    radius: parseFloat(v['--ui-radius']) || 0, bevel: /inset/.test(u.bevel || ''), scan: Number(v['--ui-scan']) || 0,
    font: u.font || '', fontFamilies: families(u.font), mono: isMono(u.font),
    weight: parseInt(u.fontWeight || '400', 10), italic: u.fontStyle === 'italic',
  };
  return r;
}

// ---- colour helpers (match themes/MaxThemes.h) ----
const rgb = (h) => [1, 3, 5].map((i) => parseInt(h.slice(i, i + 2), 16));
const toHex = (c) => '#' + c.map((v) => Math.max(0, Math.min(255, Math.round(v))).toString(16).padStart(2, '0')).join('');
const mixc = (a, b, t) => a.map((v, i) => Math.floor(v + (b[i] - v) * t + 0.5));
const shade = (c, t) => (t >= 0 ? mixc(c, [255, 255, 255], t) : mixc(c, [0, 0, 0], -t));
const lum = (h) => { const [r, g, b] = rgb(h).map((v) => { const x = v / 255; return x <= 0.03928 ? x / 12.92 : ((x + 0.055) / 1.055) ** 2.4; }); return 0.2126 * r + 0.7152 * g + 0.0722 * b; };
const contrast = (a, b) => { const x = lum(a), y = lum(b); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); };
const textOn = (t) => [t.btnFg, t.hdrFg, t.statusFg].find((c) => contrast(c, t.bg) >= 4.5) || (lum(t.bg) > 0.35 ? '#141414' : '#e6e8ee');

const PAGE_NAMES = { 1: 'MAX Tracker 1', 2: 'MAX Tracker 2', 3: 'Tracker Mini 1', 4: 'Tracker Mini 2', 5: 'Tracker Mini 3',
  6: 'MaxSample + VSTs', 7: 'Control Hub 1', 8: 'Control Hub 2', 9: 'Control Hub 3', 10: 'Control Hub 4' };

// A MAX theme as a ReaPack hub theme (the scripts' theme() fills the same shades the same way).
function hubOf(t) {
  const body = rgb(t.bg), lcd = rgb(t.deep), key = rgb(t.btnBg), ink = rgb(textOn(t)), lcdText = rgb(t.accent), accent = rgb(t.accent);
  return {
    name: t.name, model: 'MAX', group: PAGE_NAMES[t.page],
    body, body_hi: shade(body, 0.2), body_lo: shade(body, -0.45), ink, ink_dim: mixc(ink, body, 0.38), bezel: shade(body, -0.72),
    lcd, lcd_text: lcdText, lcd_dim: mixc(lcdText, lcd, 0.38), lcd_sel: rgb(t.onBg), lcd_sel_text: rgb(t.onFg), lcd_folder: rgb(t.accent2),
    key, key_hi: shade(key, 0.22), key_lo: shade(key, -0.5), key_text: rgb(t.btnFg),
    led_on: accent, led_off: mixc(accent, body, 0.72), star: rgb(t.accent2), accent, scan: t.scan > 0,
  };
}

// A ReaPack hub theme as a MAX theme: the case is the window, the LCD is the screens (MaxSample draws its screens in
// `panel` with `accent` text, the tracker its status bar), the keys are the buttons, the hub's accent is accent2.
function fromHub(h, page) {
  const H = (c) => toHex(c);
  const slug = h.name.toLowerCase().replace(/'/g, '').replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');
  const bg = H(h.body);
  const t = resolve({ id: 'hub-' + slug, name: h.name, bg, accent: H(h.lcd_text), accent2: H(h.accent), page, ui: {} }, { source: 'reapack' });
  Object.assign(t, {
    panel: H(h.lcd), line: H(mixc(h.body, h.ink, 0.22)), deep: H(h.lcd),
    btnBg: H(h.key), btnFg: H(h.key_text), btnLine: H(h.key_lo), onBg: H(h.lcd_sel), onFg: H(h.lcd_sel_text),
    hdrBg: H(shade(h.body, -0.15)), hdrFg: H(h.ink), statusBg: H(h.lcd), statusFg: H(h.lcd_text),
    faderBg: H(h.bezel), grip: H(h.accent),
    pads: [H(h.accent), H(h.lcd_text), H(h.led_on), H(h.star)], leds: [H(h.led_on), H(h.accent), '#e05a5a'],
    radius: 3, bevel: true, scan: h.scan === true ? 0.12 : 0, font: '', fontFamilies: [], mono: false, weight: 400, italic: false,
    hub: h,
  });
  return t;
}

// MAX Tracker (web) draws light text on its background everywhere, so a theme with a light case uses its screen or
// bezel as the background there, and an accent that reads on it; the case colours stay on the buttons and headers.
function webOf(t) {
  if (t.source === 'tracker' || t.source === 'tracker-mini') return null;
  const h = t.hub;
  const bg = [t.bg, toHex(h.lcd), toHex(h.bezel)].find((c) => lum(c) < 0.2) || '#101114';
  const pick = (list) => list.find((c) => contrast(c, bg) >= 3) || toHex(shade(rgb(list[0]), 0.55));
  const accent = pick([t.accent, t.accent2, t.onBg, ...t.pads]);
  const accent2 = pick([t.accent2, t.accent, ...t.pads].filter((c) => c !== accent).concat([accent]));
  const bevel = 'inset 1px 1px 0 rgba(255,255,255,0.22), inset -1px -1px 0 rgba(0,0,0,0.45)';
  // header / status bars carry some of the app's fixed light text too: keep them dark, tinted with the case colour
  const dark = (c) => (lum(c) < 0.2 ? c : toHex(mixc(rgb(bg), rgb(c), lum(bg) < 0.05 ? 0.25 : 0.15)));
  const fgOn = (fg, b) => (contrast(fg, b) >= 4.5 ? fg : accent);
  const hdrBg = dark(t.hdrBg), statusBg = dark(t.statusBg);
  return {
    id: t.id, name: t.name, bg, accent, accent2, page: t.page, source: t.source,
    ui: {
      ...(t.font ? { font: t.font } : {}), radius: t.radius + 'px', btnBg: t.btnBg, btnFg: t.btnFg, btnLine: t.btnLine,
      ...(t.bevel ? { bevel } : {}), onBg: t.onBg, onFg: t.onFg, hdrBg, hdrFg: fgOn(t.hdrFg, hdrBg), statusBg, statusFg: fgOn(t.statusFg, statusBg),
      keyBg: t.keyBg, keyIn: t.keyIn, keyFg: t.keyFg, faderBg: t.faderBg, grip: t.grip, pads: t.pads, led: t.leds,
      ...(t.scan ? { scan: t.scan } : {}),
      subFg: toHex(mixc(rgb(textOn({ ...t, bg })), rgb(bg), 0.35)), subOnBg: toHex(h.lcd), subOnFg: toHex(h.lcd_text),
    },
  };
}

const out = [];
const seen = new Set();
for (const t of THEMES) {
  const r = resolve(t);
  if (seen.has(r.id)) { r.trackerId = r.id; r.id = r.id + '-' + r.page; }  // the tracker reuses 'gameboy' on page 2
  seen.add(r.id);
  out.push(r);
}
const extras = JSON.parse(readFileSync(join(root, 'themes/extra-themes.json'), 'utf8')).themes || [];
for (const e of extras) {
  if (seen.has(e.id)) { console.error(`extra theme id "${e.id}" is already taken`); process.exit(1); }
  const r = resolve({ id: e.id, name: e.name, bg: e.bg, accent: e.accent || '#4ad9d9', accent2: e.accent2 || '#e8d168', page: e.page || 6,
    ui: { font: e.font } }, { source: e.source || 'extra' });
  for (const k of COLS) if (e[k]) r[k] = hex(e[k]);
  if (e.pads) r.pads = e.pads.map(hex);
  if (e.leds) r.leds = e.leds.map(hex);
  for (const k of ['radius', 'bevel', 'scan', 'mono', 'weight', 'italic']) if (e[k] !== undefined) r[k] = e[k];
  seen.add(r.id);
  out.push(r);
}
const hubThemes = JSON.parse(readFileSync(join(root, 'themes/reapack-hub-themes.json'), 'utf8')).themes || [];
hubThemes.forEach((h, i) => {
  const r = fromHub(h, 7 + Math.floor(i / 10));  // 10 per page, in the scripts' own order
  if (seen.has(r.id)) { console.error(`hub theme id "${r.id}" is already taken`); process.exit(1); }
  seen.add(r.id);
  out.push(r);
});
for (const t of out) if (!t.hub) t.hub = hubOf(t);

const lib = {
  format: 'max-themes', version: 1,
  about: 'Every MAX theme (MAX Tracker, Tracker Mini, MaxSample, the VSTs), colours fully resolved. Generated by max-engines/tools/gen_themes.mjs: do not edit by hand.',
  fields: {
    bg: 'window background', panel: 'panels / cards', line: 'outlines, grid lines', deep: 'wells, meters, darkest fill',
    accent: 'main accent', accent2: 'second accent', btnBg: 'button', btnFg: 'button text', btnLine: 'button outline',
    onBg: 'button on / selected', onFg: 'text on a selected button', hdrBg: 'header bar', hdrFg: 'header text',
    statusBg: 'status bar', statusFg: 'status text', keyBg: 'piano white key', keyIn: 'piano black key', keyFg: 'key labels',
    faderBg: 'fader track', grip: 'fader cap', pads: '4 pad / lane colours', leds: 'meter green, amber, red',
    radius: 'corner radius in px', bevel: 'raised 3D buttons', scan: 'scanline strength 0-1',
    font: 'CSS font stack', fontFamilies: 'named families, first installed wins', mono: 'monospaced UI',
    weight: 'font weight', italic: 'italic font',
    hub: 'the theme in the ReaPack scripts\' format (body = case, lcd = screen, key = buttons; colours [r, g, b])',
  },
  pageNames: PAGE_NAMES,
  pages: [...new Set(out.map((t) => t.page))].sort((a, b) => a - b),
  themes: out,
};
writeFileSync(join(root, 'themes/max-themes.json'), JSON.stringify(lib, null, 1) + '\n');

const c = (h) => '0xff' + h.slice(1);
const s = (x) => JSON.stringify(x);
const inc = out.map((t) => `    {${s(t.id)}, ${s(t.name)}, ${t.page}, ${COLS.map((k) => c(t[k])).join(', ')},
     {${t.pads.map(c).join(', ')}}, {${t.leds.map(c).join(', ')}}, ${t.radius.toFixed(1)}f, ${t.bevel}, ${t.scan.toFixed(2)}f,
     ${s(t.fontFamilies.join(','))}, ${t.mono}, ${t.weight}, ${t.italic}},`);
writeFileSync(join(root, 'themes/MaxThemes.inc'), `// GENERATED from themes/max-themes.json by tools/gen_themes.mjs: do not edit by hand.
// Fields: id, name, page, ${COLS.join(', ')},
//         pads[4], leds[3], radius, bevel, scan, font families, mono, weight, italic
${inc.join('\n')}
`);
// ---- ReaPack scripts: every theme in their format, fully resolved (no theme() call needed) ----
const lua = (v) => Array.isArray(v) ? `{ ${v.join(', ')} }` : typeof v === 'string' ? JSON.stringify(v) : String(v);
const HUB_KEYS = ['name', 'model', 'group', 'body', 'body_hi', 'body_lo', 'ink', 'ink_dim', 'bezel', 'lcd', 'lcd_text', 'lcd_dim', 'lcd_sel',
  'lcd_sel_text', 'lcd_folder', 'key', 'key_hi', 'key_lo', 'key_text', 'led_on', 'led_off', 'star', 'accent', 'scan'];
mkdirSync(join(root, 'themes/reapack'), { recursive: true });
writeFileSync(join(root, 'themes/reapack/MAX_themes.lua'), `-- GENERATED from max-engines themes/max-themes.json by tools/gen_themes.mjs: do not edit by hand.
-- Every MAX theme (MAX Tracker, Tracker Mini, MaxSample, the MAX plugins) in the Control Hub / Sample Browser theme format,
-- with every shade filled in. Append them to a script's themes list:
--   local MAX = dofile(script_dir .. "MAX_themes.lua")
--   for _, t in ipairs(MAX) do themes[#themes + 1] = t end
-- Each table also carries max_id, the id the MAX apps and plugins use (for the shared theme file).
return {
${out.filter((t) => t.source !== 'reapack').map((t) => '  { max_id = ' + JSON.stringify(t.id) + ', ' + HUB_KEYS.filter((k) => t.hub[k] !== undefined).map((k) => `${k} = ${lua(t.hub[k])}`).join(', ') + ' },').join('\n')}
}
`);
// ---- MAX Tracker (web): the themes it doesn't have yet, in its own theme.js shape ----
mkdirSync(join(root, 'themes/web'), { recursive: true });
const web = out.map(webOf).filter(Boolean);
writeFileSync(join(root, 'themes/web/sharedThemes.js'), `// GENERATED from max-engines themes/max-themes.json by tools/gen_themes.mjs: do not edit by hand.
// The MAX themes that aren't in this app's own list: MaxSample and the MAX plugins (page 6) and the Control Hub /
// Sample Browser ReaPack themes (pages 7-10). src/lib/theme.js appends them to THEMES.
export const SHARED_THEME_PAGE_NAMES = ${JSON.stringify(PAGE_NAMES)};
export const SHARED_THEMES = ${JSON.stringify(web, null, 1)};
`);
console.log(`${out.length} themes on pages ${lib.pages.join(', ')}`);
