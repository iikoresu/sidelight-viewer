const board = document.querySelector('.board');
const images = [...board.querySelectorAll('.ref')];
let layer = 1;
let drag = null;
let lastTap = null;

function select(image) {
  for (const ref of images) {
    ref.classList.toggle('active', image === ref);
    ref.setAttribute('aria-pressed', image === ref);
  }
  image.style.zIndex = ++layer;
}

function clamp(n, low, high) {
  return Math.min(high, Math.max(low, n));
}

// Use percentages so the arrangement survives a change in viewport size.
function move(image, x, y) {
  const margin = 36;
  const left = clamp(x, margin - image.offsetWidth, board.clientWidth - margin);
  const top = clamp(y, margin - image.offsetHeight, board.clientHeight - margin);
  image.style.left = (100 * left / board.clientWidth) + '%';
  image.style.top = (100 * top / board.clientHeight) + '%';
  image.style.bottom = 'auto';
}

function zoom(image, factor, x, y) {
  const width = image.offsetWidth;
  const next = clamp(width * factor, 80, board.clientWidth * 1.6);
  const left = image.offsetLeft + x * (1 - next / width);
  const top = image.offsetTop + y * (1 - next / width);
  image.style.width = (100 * next / board.clientWidth) + '%';
  move(image, left, top);
}

for (const image of images) {
  image.addEventListener('pointerdown', e => {
    if (drag || e.button !== 0) return;
    select(image);
    image.setPointerCapture(e.pointerId);
    drag = {id: e.pointerId, startX: e.clientX, startY: e.clientY, x: e.clientX - image.offsetLeft, y: e.clientY - image.offsetTop};
  });
  image.addEventListener('pointermove', e => {
    if (drag?.id === e.pointerId) move(image, e.clientX - drag.x, e.clientY - drag.y);
  });
  image.addEventListener('pointerup', e => {
    if (e.pointerType !== 'touch' || drag?.id !== e.pointerId) return;
    if (Math.hypot(e.clientX - drag.startX, e.clientY - drag.startY) > 8) {
      lastTap = null;
      return;
    }
    if (lastTap?.image === image && e.timeStamp - lastTap.time < 400 &&
        Math.hypot(e.clientX - lastTap.x, e.clientY - lastTap.y) < 32) {
      zoom(image, 1.3, e.offsetX, e.offsetY);
      lastTap = null;
    } else {
      lastTap = {image, time:e.timeStamp, x:e.clientX, y:e.clientY};
    }
  });
  image.addEventListener('lostpointercapture', e => {
    if (drag?.id === e.pointerId) drag = null;
  });
  image.addEventListener('wheel', e => {
    if (e.ctrlKey || e.metaKey || drag || !e.deltaY) return;
    e.preventDefault();
    select(image);
    zoom(image, Math.pow(1.1, -Math.sign(e.deltaY)), e.offsetX, e.offsetY);
  }, {passive:false});
  image.addEventListener('click', e => {
    if (!e.detail) select(image);
  });
  image.addEventListener('keydown', e => {
    const step = e.shiftKey ? 24 : 6;
    const arrows = {ArrowUp:[0,-step], ArrowDown:[0,step], ArrowRight:[step,0], ArrowLeft:[-step,0]};
    if (e.altKey || e.ctrlKey || e.metaKey || (!Object.hasOwn(arrows,e.key) && !['+','=','-'].includes(e.key))) return;
    e.preventDefault();
    select(image);
    if (arrows[e.key]) {
      const [dx,dy] = arrows[e.key];
      move(image, image.offsetLeft + dx, image.offsetTop + dy);
    } else {
      zoom(image, e.key === '-' ? 1 / 1.1 : 1.1, image.offsetWidth / 2, image.offsetHeight / 2);
    }
  });
}

document.querySelector('#reset').addEventListener('click', () => {
  for (const image of images) image.removeAttribute('style');
  select(images[0]);
});

const dialog = document.querySelector('dialog');
const video = dialog.querySelector('video');
document.querySelector('.play').addEventListener('click', e => {
  if (!dialog.showModal || e.metaKey || e.ctrlKey) return;
  e.preventDefault();
  dialog.showModal();
  video.currentTime = 0;
  video.play().catch(() => {});
});
dialog.querySelector('button').addEventListener('click', () => dialog.close());
dialog.addEventListener('click', e => {
  if (e.target === dialog) dialog.close();
});
dialog.addEventListener('close', () => video.pause());
