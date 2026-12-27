const COMPANION_VIEW_ROUTES = Object.freeze({
  measurements: {target: 'measurementsView', fallbackLabel: 'Measurements'},
  h4: {target: 'h4View', fallbackLabel: 'NanoVNA-H4'},
  files: {target: 'sdFilesView', fallbackLabel: 'SD files'},
  settings: {target: 'settingsView', fallbackLabel: 'Settings'}
});

const FALLBACK_VIEW_ROLES = Object.entries(COMPANION_VIEW_ROUTES).map(([id, route]) => ({
  id,
  label: route.fallbackLabel
}));

function showCompanionView(viewId) {
  const route = COMPANION_VIEW_ROUTES[viewId];
  if (!route) return;
  document.querySelectorAll('[data-ui-view]').forEach(view => {
    view.classList.toggle('hidden', view.id !== route.target);
  });
  document.querySelectorAll('#companionNavigation [data-view-id]').forEach(button => {
    const active = button.dataset.viewId === viewId;
    button.setAttribute('aria-current', active ? 'page' : 'false');
  });
  document.documentElement.dataset.activeView = viewId;
  localStorage.setItem('dipstick-view', viewId);
}

function renderCompanionNavigation(screenRoles) {
  const nav = byId('companionNavigation');
  if (!nav) return;
  const candidates = Array.isArray(screenRoles?.views) ? screenRoles.views : FALLBACK_VIEW_ROLES;
  const roles = candidates.filter(role => COMPANION_VIEW_ROUTES[role?.id] &&
    typeof role.label === 'string' && role.label.trim() && role.label.length <= 40);
  const availableRoles = roles.length === Object.keys(COMPANION_VIEW_ROUTES).length
    ? roles : FALLBACK_VIEW_ROLES;
  nav.replaceChildren();
  for (const role of availableRoles) {
    const button = document.createElement('button');
    button.type = 'button';
    button.dataset.viewId = role.id;
    button.dataset.fontRole = 'label';
    button.textContent = role.label;
    button.addEventListener('click', () => showCompanionView(role.id));
    nav.append(button);
  }
  const savedView = localStorage.getItem('dipstick-view');
  const initialView = availableRoles.some(role => role.id === savedView)
    ? savedView : availableRoles[0].id;
  showCompanionView(initialView);
}