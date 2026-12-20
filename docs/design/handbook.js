'use strict';
const $ = selector => document.querySelector(selector);
const sections = [...document.querySelectorAll('main section')];
const links = [...document.querySelectorAll('nav a')];
const nav = $('nav'), side = $('#side'), search = $('input'), hits = $('#hits');
const compact = matchMedia('(max-width:800px)');
const normalized = text => text.replace(/\s+/g,' ').trim().toLowerCase();
const index = sections.map((s,i) => {
  const title = links[i].textContent;
  if (i) {
    const label = document.createElement('div');
    label.className = 'eyebrow';
    label.textContent = 'ENGINE DESIGN  /  ' + String(i+1).padStart(2,'0');
    s.prepend(label);
  }
  return {title, href:'#'+s.id, body: s.textContent.replace(/\s+/g,' ').trim()};
});

function menu(open) {
  side.classList.toggle('open',open);
  $('#menu').setAttribute('aria-expanded',String(open));
}
$('#menu').onclick = () => menu(!side.classList.contains('open'));
document.addEventListener('click', e => {
  if (!e.target.closest('#side,#menu') || e.target.closest('a')) menu(false);
});
function filter() {
  const query = normalized(search.value);
  hits.replaceChildren();
  nav.hidden = Boolean(query);
  if (!query) return;
  for (const item of index) {
    const pos = normalized(item.body).indexOf(query);
    if (pos < 0) continue;
    const a = document.createElement('a'), snippet = document.createElement('small');
    a.href = item.href;
    a.textContent = item.title;
    snippet.textContent = (pos>10?'…':'') + item.body.slice(Math.max(0,pos-10),pos+36)+'…';
    a.append(snippet);
    hits.append(a);
  }
  if (!hits.childElementCount) hits.textContent = '未找到章节，请换个关键词。';
}
search.oninput = filter;
document.addEventListener('keydown', e => {
  if (e.key === '/' && e.target !== search && !e.ctrlKey && !e.metaKey) {
    e.preventDefault();
    if (compact.matches) menu(true);
    search.focus();search.select();
  }
  if (e.key === 'Enter' && e.target === search) hits.querySelector('a')?.click();
  if (e.key === 'Escape') {
    search.value='';filter();search.blur();menu(false);
  }
});
function track() {
  const max = document.documentElement.scrollHeight - innerHeight;
  const active = scrollY >= max-2 ? sections.length-1 :
    Math.max(0, sections.findLastIndex(s=>s.getBoundingClientRect().top <= 120));
  links.forEach((link,i)=>{
    if (i === active) link.setAttribute('aria-current','location');
    else link.removeAttribute('aria-current');
  });
  $('#progress').style.width = (100*scrollY/Math.max(1,max))+'%';
}
addEventListener('scroll',track,{passive:true});
addEventListener('resize',track);
addEventListener('load',track);
track();
$('#print').onclick = () => print();
try { document.documentElement.classList.toggle('dark',localStorage.getItem('ce-handbook')==='dark'); } catch {}
$('#theme').onclick = () => {
  const dark = document.documentElement.classList.toggle('dark');
  try {localStorage.setItem('ce-handbook', dark?'dark':'light');} catch {}
};
let removed = false;
$('#swap').onclick = () => {
  removed = !removed;
  $('#swap').textContent = removed?'恢复初始状态':'移除实体 2 的速度';
  $('#s2').textContent = removed?'0':'2';
  $('#s3').textContent = removed?'2':'3';
  $('#v2').textContent = removed?'V₃':'V₂';
  $('#v3').hidden = removed;
  $('#explain').textContent = removed ?
    'V₃ 填入第 2 行，槽位 3 的索引随之改为 2。实体 2 仍存活，只失去了速度。' :
    '索引保存行号加一。0 表示缺失，槽位 3 的速度在第 3 行。';
};
// p50 milliseconds per 16 steps, from the managed ECS prototype benchmark.
// Rows: 1k, 10k, 100k. Columns: stable, sparse, churn.
const measurements = [
  [[.990,.071,2.169],[.325,.002,.502],[.839,.136,1.612]],
  [[10.013,.717,17.226],[3.179,.009,.695],[9.227,1.564,11.651]],
  [[89.497,6.370,130.080],[28.181,.085,2.150],[89.947,15.712,97.840]]
];
function draw() {
  const values = measurements[$('#size').selectedIndex][$('#load').selectedIndex];
  document.querySelectorAll('.bars div').forEach((row,i)=>{
    row.querySelector('b').style.width = (100*values[i]/Math.max(...values))+'%';
    row.querySelector('output').textContent = values[i].toFixed(3);
  });
}
$('#size').onchange = $('#load').onchange = draw;
draw();

function compareDraws() {
  const count = $('#draw-count').value;
  for (const cell of document.querySelectorAll('#old-pass, #old-batch, .draw-n')) {
    cell.textContent = count;
  }
}
$('#draw-count').onchange = compareDraws;
compareDraws();

// Block assignment only. The worker pool can dequeue these blocks in any order.
function showMapBlocks() {
  const blocks = Number($('#map-blocks').value);
  const striped = $('#map-order').value === 'striped';
  const size = 256 / blocks;
  const costs = Array(blocks).fill(0);
  const tiles = [];
  for (let i = 0; i < 256; i++) {
    const block = Math.floor(i / size);
    const heavy = striped ? i % 8 === 0 : i < 32;
    if (heavy) costs[block]++;
    const tile = document.createElementNS('http://www.w3.org/2000/svg', 'rect');
    const x = i % 32, y = Math.floor(i / 32);
    tile.setAttribute('x', 2 + 20*x + Math.floor(x / size)*6);
    tile.setAttribute('y', 2 + 15*y + Math.floor(y / Math.max(1, size/32))*5);
    tile.setAttribute('width', 18);
    tile.setAttribute('height', 13);
    tile.setAttribute('rx', heavy ? 6 : 2);
    tile.setAttribute('fill', heavy ? '#d46018' : block%2 ? '#8bbac7' : '#b6d7df');
    tiles.push(tile);
  }
  $('#map-grid').replaceChildren(...tiles);
  $('#map-summary').textContent = `每块 ${size} 项。${costs.filter(n => n > 0).length} 个块含有重项，单块最多 ${Math.max(...costs)} 个重项。`;
}
$('#map-blocks').onchange = showMapBlocks;
$('#map-order').onchange = showMapBlocks;
showMapBlocks();

// Orthographic visibility diagram. The four illustrative centers use world coordinates.
function showVisibility() {
  const frame = Number($('#camera-frame').value);
  const cx = (frame - 12) / 32, cy = (frame * 3 % 17 - 8) / 32;
  const filtered = Math.floor(frame / 4) % 3;
  const reverse = $('#tie-order').getAttribute('aria-pressed') === 'true';
  const items = [
    {id:'A', x:-.08, y:0, z:3, material:1, color:'#19cfb6'},
    {id:'B', x:.08, y:0, z:3, material:1, color:'#ff963d'},
    {id:'C', x:-1.22, y:-.36, z:6, material:2, color:'#7989eb'},
    {id:'D', x:1.15, y:.28, z:5, material:0, color:'#e05e98'}
  ];
  const visible = items.filter(p => p.material !== filtered &&
    Math.abs(p.x - cx) <= 1.25 && p.y - cy >= -1.5 && p.y - cy <= 1.25);
  if (reverse) visible.reverse();
  visible.sort((a,b) => b.z - a.z);
  function triangle(p, x, y, scale, opacity) {
    const shape = document.createElementNS('http://www.w3.org/2000/svg', 'polygon');
    shape.setAttribute('points', '-.25,.25 .25,.25 0,-.5');
    shape.setAttribute('transform', `translate(${x} ${y}) scale(${scale})`);
    shape.setAttribute('fill', p.color);
    shape.setAttribute('opacity', opacity);
    return shape;
  }
  $('#camera-box').setAttribute('transform', `translate(${58+cx*66} ${52-cy*66})`);
  $('#world-items').replaceChildren(...items.map(p =>
    triangle(p,124+p.x*66,118-p.y*66,66,visible.includes(p) ? .84 : .25)));
  $('#screen-items').replaceChildren(...visible.map(p =>
    triangle(p,378+(p.x-cx)*96,118-(p.y-cy)*96,96,.65)));
  $('#frame-number').textContent = frame;
  const order = visible.map(p => p.id).join(' → ') || '无';
  $('#visibility-order').textContent = `过滤材质 ${filtered}，绘制顺序为 ${order}。`;
}
$('#tie-order').onclick = () => {
  const button = $('#tie-order');
  const reversed = button.getAttribute('aria-pressed') !== 'true';
  button.setAttribute('aria-pressed', String(reversed));
  button.textContent = reversed ? '恢复稳定顺序' : '颠倒同深度顺序';
  showVisibility();
};
$('#camera-frame').oninput = showVisibility;
showVisibility();

// Both halves of the example belong in the same compilation unit.
const copyPipeline = document.createElement('button');
copyPipeline.textContent = '复制完整 Game.cs';
$('#copy-pipeline').append(copyPipeline);
copyPipeline.onclick = async () => {
  const source = ['#pipeline-entry', '#pipeline-draw']
    .map(id => $(id + ' ~ pre code').textContent).join('\n\n');
  try {
    await navigator.clipboard.writeText(source);
    copyPipeline.textContent = '已复制两段代码';
  } catch {
    const field = document.createElement('textarea');
    field.readOnly = true;
    field.value = source;
    field.style.width = '100%';
    field.rows = 8;
    field.setAttribute('aria-label', '完整 Game.cs，按 Ctrl+C 复制');
    copyPipeline.replaceWith(field);
    field.select();
  }
};
const surfaceState = document.querySelector('#ecs-image-state');
surfaceState?.addEventListener('change', () => {
  document.querySelector('#ecs-frame').src = 'design/ecs-' + surfaceState.value + '.png';
  document.querySelector('#ecs-note').textContent = surfaceState.selectedOptions[0].dataset.note;
});
