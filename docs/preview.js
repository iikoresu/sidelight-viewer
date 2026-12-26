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

// Keep part of every image reachable. Percentages survive viewport changes.
function place(image, left, top, width, height) {
  const frame = board.getBoundingClientRect();
  const margin = Math.min(36, width, height);
  image.style.left = 100 * clamp(left - frame.left, margin - width, frame.width - margin) / frame.width + '%';
  image.style.top = 100 * clamp(top - frame.top, margin - height, frame.height - margin) / frame.height + '%';
  image.style.bottom = 'auto';
  image.style.width = 100 * width / frame.width + '%';
}

// Keep the anchor fixed: the opposite corner, opposite edge midpoint or pointer.
function resize(image, rect, scale, anchorX, anchorY) {
  const min = 40 / Math.min(rect.width, rect.height);
  const max = 1.6 * board.clientWidth / rect.width;
  scale = clamp(scale, min, max);
  place(image, rect.left + anchorX * (1 - scale), rect.top + anchorY * (1 - scale),
    rect.width * scale, rect.height * scale);
}

function hitTest(image, e) {
  const rect = image.getBoundingClientRect();
  const x = e.clientX - rect.left;
  const y = e.clientY - rect.top;
  const touch = e.pointerType === 'touch';
  const limit = Math.min(rect.width, rect.height) / 4;
  const corner = Math.min(touch ? 22 : 16, limit);
  const edge = Math.min(touch ? 11 : 6, limit);
  const nearX = Math.min(x, rect.width - x);
  const nearY = Math.min(y, rect.height - y);
  const atCorner = nearX <= corner && nearY <= corner;
  const horizontal = atCorner || nearX <= edge ? (x < rect.width / 2 ? -1 : 1) : 0;
  const vertical = atCorner || nearY <= edge ? (y < rect.height / 2 ? -1 : 1) : 0;
  const direction = (vertical < 0 ? 'n' : vertical > 0 ? 's' : '') +
                    (horizontal < 0 ? 'w' : horizontal > 0 ? 'e' : '');
  image.style.cursor = direction ? direction + '-resize' : 'move';
  return {rect, horizontal, vertical};
}

function dragTo(image, e) {
  const {rect, horizontal, vertical} = drag;
  const dx = e.clientX - drag.startX;
  const dy = e.clientY - drag.startY;
  if (!horizontal && !vertical) {
    place(image, rect.left + dx, rect.top + dy, rect.width, rect.height);
    return;
  }
  // Project the pointer delta onto the diagonal or single axis, as in Sidelight.
  const x = horizontal * rect.width;
  const y = vertical * rect.height;
  const scale = 1 + (dx * x + dy * y) / (x * x + y * y);
  resize(image, rect, scale, (rect.width - x) / 2, (rect.height - y) / 2);
}

for (const image of images) {
  image.addEventListener('pointerdown', e => {
    if (drag || e.button !== 0) return;
    select(image);
    image.setPointerCapture(e.pointerId);
    drag = {id: e.pointerId, startX: e.clientX, startY: e.clientY, ...hitTest(image, e)};
  });
  image.addEventListener('pointermove', e => {
    if (!drag) hitTest(image, e);
    else if (drag.id === e.pointerId) dragTo(image, e);
  });
  image.addEventListener('pointerup', e => {
    if (drag?.id !== e.pointerId || e.pointerType !== 'touch') return;
    if (drag.horizontal || drag.vertical || Math.hypot(e.clientX - drag.startX, e.clientY - drag.startY) > 8) {
      lastTap = null;
      return;
    }
    if (lastTap?.image === image && e.timeStamp - lastTap.time < 400 &&
        Math.hypot(e.clientX - lastTap.x, e.clientY - lastTap.y) < 32) {
      const rect = image.getBoundingClientRect();
      resize(image, rect, 1.3, e.clientX - rect.left, e.clientY - rect.top);
      lastTap = null;
    } else {
      lastTap = {image, time: e.timeStamp, x: e.clientX, y: e.clientY};
    }
  });
  image.addEventListener('lostpointercapture', e => {
    if (drag?.id === e.pointerId) drag = null;
  });
  image.addEventListener('wheel', e => {
    if (e.ctrlKey || e.metaKey || drag || !e.deltaY) return;
    e.preventDefault();
    select(image);
    const rect = image.getBoundingClientRect();
    resize(image, rect, Math.pow(1.1, -Math.sign(e.deltaY)), e.clientX - rect.left, e.clientY - rect.top);
  }, {passive: false});
  image.addEventListener('click', e => {
    if (!e.detail) select(image);
  });
  image.addEventListener('keydown', e => {
    const step = e.shiftKey ? 24 : 6;
    const arrows = {ArrowUp:[0,-step], ArrowDown:[0,step], ArrowRight:[step,0], ArrowLeft:[-step,0]};
    if (drag || e.altKey || e.ctrlKey || e.metaKey || (!Object.hasOwn(arrows,e.key) && !['+','=','-'].includes(e.key))) return;
    e.preventDefault();
    select(image);
    const rect = image.getBoundingClientRect();
    if (arrows[e.key]) {
      const [dx, dy] = arrows[e.key];
      place(image, rect.left + dx, rect.top + dy, rect.width, rect.height);
    } else {
      resize(image, rect, e.key === '-' ? 1 / 1.1 : 1.1, rect.width / 2, rect.height / 2);
    }
  });
}

document.querySelector('#reset').addEventListener('click', () => {
  drag = lastTap = null;
  for (const image of images) image.removeAttribute('style');
  select(images[0]);
});
