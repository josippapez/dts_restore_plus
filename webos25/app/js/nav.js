/* DTS Enabler - spatial (D-pad) navigation and remote-key handling.
 * Part of the frontend controller (see core.js); plain script, shares globals with its siblings. */

"use strict";

/* ---------------------------------------------------------------------- */
/* Spatial (D-pad) navigation                                             */
/* ---------------------------------------------------------------------- */

var KEY = { LEFT: 37, UP: 38, RIGHT: 39, DOWN: 40, ENTER: 13, BACK: 461 };

// A hidden element has no client rects; its rect would sit at 0,0 and pull
// the D-pad there.
function focusables() {
  return Array.prototype.slice.call(document.querySelectorAll("[data-nav]"))
    .filter(function (el) { return !el.disabled && el.getClientRects().length > 0; });
}

function currentFocusIndex(list) {
  for (var i = 0; i < list.length; i++) {
    if (list[i].classList.contains("is-focused")) return i;
  }
  return -1;
}

function setFocus(el) {
  Array.prototype.slice.call(document.querySelectorAll("[data-nav]"))
    .forEach(function (n) { n.classList.remove("is-focused"); });
  currentFocus = el || null;
  if (!el) return;
  el.classList.add("is-focused");
  if (typeof el.focus === "function") { try { el.focus(); } catch (e) {} }
  // The body's scroll-padding keeps the ring clear of the header and the bottom edge.
  el.scrollIntoView({ block: "nearest", inline: "nearest" });
  // Near the top of a screen, show the screen from its top rather than cut under the header.
  var body = el.closest ? el.closest(".screen") : null;
  if (body && el.getBoundingClientRect().top - body.getBoundingClientRect().top + body.scrollTop < 300) body.scrollTop = 0;
}

// Nothing focusable that way (e.g. a card of plain text above the buttons):
// scroll instead, so the D-pad alone reaches the whole page.
function scrollPage(dir) {
  var grid = document.querySelector(".screen:not([hidden])");
  if (grid) grid.scrollTop += (dir === KEY.UP ? -1 : 1) * Math.round(grid.clientHeight * 0.6);
}

/* Geometry-based nearest-neighbour navigation. */
function move(dir) {
  var list = focusables();
  if (!list.length) return;
  var idx = currentFocusIndex(list);
  if (idx < 0) { setFocus(list[0]); return; }

  var cur = list[idx].getBoundingClientRect();
  var cx = cur.left + cur.width / 2;
  var cy = cur.top + cur.height / 2;
  // A target in the same card wins over a closer one in the next card, so Down
  // from the last stepper reaches that card's Save before the card below.
  var curCard = list[idx].closest(".card");

  var best = null, bestScore = Infinity, bestSame = false;
  list.forEach(function (el, i) {
    if (i === idx) return;
    var r = el.getBoundingClientRect();
    var ex = r.left + r.width / 2;
    var ey = r.top + r.height / 2;
    var dx = ex - cx, dy = ey - cy;
    var ok =
      (dir === KEY.LEFT && dx < -4) ||
      (dir === KEY.RIGHT && dx > 4) ||
      (dir === KEY.UP && dy < -4) ||
      (dir === KEY.DOWN && dy > 4);
    if (!ok) return;
    // Gaps between the boxes, not their centres: a wide button right above a small
    // one is closer than a far one whose centre lines up. Centres only break ties.
    var gapX = Math.max(0, r.left - cur.right, cur.left - r.right);
    var gapY = Math.max(0, r.top - cur.bottom, cur.top - r.bottom);
    var across = dir === KEY.LEFT || dir === KEY.RIGHT;
    var score = (across ? gapX : gapY) + (across ? gapY : gapX) * 2 + Math.abs(across ? dy : dx) / 100;
    var same = !!curCard && curCard.contains(el);
    if (bestSame && !same) return;
    if ((same && !bestSame) || score < bestScore) { bestScore = score; best = el; bestSame = same; }
  });
  if (best) setFocus(best);
  else if (dir === KEY.UP || dir === KEY.DOWN) scrollPage(dir);
}

function activate(el) { if (el) el.click(); }

function onKey(e) {
  var list = focusables();
  var idx = currentFocusIndex(list);
  var cur = idx >= 0 ? list[idx] : null;
  switch (e.keyCode) {
    case KEY.LEFT:  move(KEY.LEFT);  e.preventDefault(); break;
    case KEY.RIGHT: move(KEY.RIGHT); e.preventDefault(); break;
    case KEY.UP:    move(KEY.UP);    e.preventDefault(); break;
    case KEY.DOWN:  move(KEY.DOWN);  e.preventDefault(); break;
    case KEY.ENTER: activate(cur);   e.preventDefault(); break;
    case KEY.BACK:
      // On any other screen BACK goes back; on home the platform closes the app.
      if (currentScreen) { goBack(); e.preventDefault(); }
      break;
    default: break;
  }
}

function wirePointerFocus() {
  Array.prototype.slice.call(document.querySelectorAll("[data-nav]"))
    .forEach(function (el) {
      el.addEventListener("mouseenter", function () { if (!el.disabled) setFocus(el); });
      // This runs after the button's own handler: one that opened a screen has
      // already moved focus there, and this button is hidden now.
      el.addEventListener("click", function () {
        if (!el.disabled && el.getClientRects().length > 0) setFocus(el);
      });
    });
}
