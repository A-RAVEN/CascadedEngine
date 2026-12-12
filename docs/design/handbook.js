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
