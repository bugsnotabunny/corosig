// Drag-to-resize for the Hextra sidebar; width persists in localStorage.
(function () {
  const KEY = "corosig-sidebar-width";
  const MIN = 180;
  const MAX = 560;
  const DEFAULT = 256; // 16rem, Hextra's stock width

  const sidebar = document.querySelector(".hextra-sidebar-container");
  if (!sidebar) return;

  const apply = (w) =>
    document.documentElement.style.setProperty("--corosig-sidebar-width", w + "px");

  const saved = parseInt(localStorage.getItem(KEY), 10);
  if (saved >= MIN && saved <= MAX) apply(saved);

  const handle = document.createElement("div");
  handle.className = "corosig-sidebar-resize";
  handle.title = "Drag to resize, double-click to reset";
  sidebar.appendChild(handle);

  let startX = 0;
  let startW = 0;

  handle.addEventListener("pointerdown", (e) => {
    e.preventDefault();
    startX = e.clientX;
    startW = sidebar.getBoundingClientRect().width;
    handle.setPointerCapture(e.pointerId);
    handle.classList.add("dragging");
    document.body.style.userSelect = "none";
  });

  handle.addEventListener("pointermove", (e) => {
    if (!handle.hasPointerCapture(e.pointerId)) return;
    apply(Math.min(MAX, Math.max(MIN, startW + e.clientX - startX)));
  });

  const stop = (e) => {
    if (!handle.hasPointerCapture(e.pointerId)) return;
    handle.releasePointerCapture(e.pointerId);
    handle.classList.remove("dragging");
    document.body.style.userSelect = "";
    localStorage.setItem(KEY, Math.round(sidebar.getBoundingClientRect().width));
  };
  handle.addEventListener("pointerup", stop);
  handle.addEventListener("pointercancel", stop);

  handle.addEventListener("dblclick", () => {
    apply(DEFAULT);
    localStorage.removeItem(KEY);
  });
})();
