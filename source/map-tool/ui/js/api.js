let csrf = null;

export function setCsrf(token) {
  csrf = token || null;
}

export class ApiError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

export async function api(path, body) {
  const options = { method: body === undefined ? 'GET' : 'POST', credentials: 'same-origin', headers: {} };
  if (body !== undefined) {
    options.headers['Content-Type'] = 'application/json';
    if (csrf) options.headers['X-CSRF'] = csrf;
    options.body = JSON.stringify(body);
  }
  let response;
  try {
    response = await fetch(path, options);
  } catch {
    throw new ApiError(0, 'The server is not answering. Is it running?');
  }
  let data = null;
  try {
    data = await response.json();
  } catch {
    data = null;
  }
  if (!response.ok) {
    if (response.status === 401 && path.startsWith('/api/admin/')) window.dispatchEvent(new CustomEvent('xd:signed-out'));
    throw new ApiError(response.status, (data && (data.error || data.message)) || `Request failed (${response.status}).`);
  }
  return data;
}

export async function apiBytes(path, bytes) {
  const options = { method: bytes === undefined ? 'GET' : 'POST', credentials: 'same-origin', headers: {} };
  if (bytes !== undefined) {
    options.headers['Content-Type'] = 'application/octet-stream';
    if (csrf) options.headers['X-CSRF'] = csrf;
    options.body = bytes;
  }
  let response;
  try {
    response = await fetch(path, options);
  } catch {
    throw new ApiError(0, 'The server is not answering. Is it running?');
  }
  if (!response.ok) {
    if (response.status === 401) window.dispatchEvent(new CustomEvent('xd:signed-out'));
    let message = '';
    try { message = (await response.json()).error; } catch { }
    throw new ApiError(response.status, message || `Request failed (${response.status}).`);
  }
  return bytes === undefined ? response.arrayBuffer() : response.json();
}

export function stream(path, handlers, onstate = () => {}) {
  if (window.chrome?.webview) {
    const listener = (event) => {
      let message;
      try {
        message = JSON.parse(event.data);
      } catch {
        return;
      }
      const fn = message && handlers[message.event];
      if (fn) fn(message.data);
    };
    window.chrome.webview.addEventListener('message', listener);
    onstate(true);
    return { close: () => window.chrome.webview.removeEventListener('message', listener) };
  }

  const source = new EventSource(path);
  source.onopen = () => onstate(true);
  source.onerror = () => onstate(false);
  for (const [name, fn] of Object.entries(handlers)) {
    source.addEventListener(name, (event) => {
      let data;
      try {
        data = JSON.parse(event.data);
      } catch {
        return;
      }
      fn(data);
    });
  }
  return source;
}
