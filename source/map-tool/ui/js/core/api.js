export async function api(path, body) {
  const response = await fetch(`/api/${path}`, body === undefined ? {} : {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body),
  });
  const data = await response.json().catch(() => ({}));
  if (!response.ok) throw new Error(data.error || `${path}: HTTP ${response.status}`);
  return data;
}

export async function apiBytes(path) {
  const response = await fetch(`/api/${path}`);
  if (!response.ok) {
    const data = await response.json().catch(() => ({}));
    throw new Error(data.error || `${path}: HTTP ${response.status}`);
  }
  return response.arrayBuffer();
}

export function post(action) {
  window.chrome?.webview?.postMessage(JSON.stringify({ action }));
}
