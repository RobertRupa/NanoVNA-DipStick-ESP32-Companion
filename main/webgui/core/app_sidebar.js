function createSdAppSidebar(sidebar, toggle, documentRef) {
  let open = true;

  function setOpen(nextOpen) {
    open = Boolean(nextOpen);
    sidebar.inert = !open;
    sidebar.setAttribute('aria-hidden', String(!open));
    documentRef.body.classList.toggle('sd-app-sidebar-open', open);
    toggle.textContent = open ? 'Hide apps' : 'Show apps';
    toggle.setAttribute('aria-expanded', String(open));
    toggle.setAttribute('aria-label', open ? 'Hide applications sidebar' : 'Show applications sidebar');
  }

  toggle.addEventListener('click', () => setOpen(!open));
  setOpen(open);

  return {
    close: () => setOpen(false),
    open: () => setOpen(true),
    toggle: () => setOpen(!open)
  };
}