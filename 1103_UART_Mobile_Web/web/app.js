"use strict";
const el = id => document.getElementById(id);
const syncButton = el("sync");
const canvas = el("chart");
const errorNames = {TIMEOUT: "应答超时", PULSE: "脉宽异常", CHECKSUM: "校验失败", DATA: "读数无效", TIMER: "计时器异常"};
let chartHistory = [];
let chartKey = "";
let online = false;
let posting = false;
let pending = false;
let actionError = "";
let actionVersion = 0;

function text(id, value) {
  if (el(id).textContent !== String(value)) el(id).textContent = value;
}

// Keep the wall time and zone used by the PC, independent of the phone zone.
function receivedTime(iso, short = false) {
  if (!iso) return "—";
  return short ? iso.slice(11, 19) : iso.slice(0, 19).replace("T", " ");
}

function status(state, label) {
  el("status").dataset.state = state;
  text("status", label);
}

function buttonState() {
  syncButton.disabled = !online || posting || pending;
  text("sync", posting || pending ? "正在校时…" : "用电脑时间校准开发板");
}

function drawChart() {
  const width = canvas.clientWidth;
  const height = canvas.clientHeight;
  if (width < 12 || height < 12) return;
  const ratio = Math.min(window.devicePixelRatio || 1, 3);
  canvas.width = Math.round(width * ratio);
  canvas.height = Math.round(height * ratio);
  const ctx = canvas.getContext("2d");
  ctx.scale(ratio, ratio);
  ctx.strokeStyle = "#2b4257";
  ctx.setLineDash([3, 4]);
  for (let i = 0; i < 5; i++) {
    const y = 5 + (height - 10) * i / 4;
    ctx.beginPath();
    ctx.moveTo(1, y);
    ctx.lineTo(width - 1, y);
    ctx.stroke();
  }
  if (!chartHistory.length) return;
  ctx.setLineDash([]);
  ctx.lineWidth = 2;
  ctx.lineJoin = "round";
  const times = chartHistory.map(sample => Date.parse(sample.received_at));
  const span = times.at(-1) - times[0];
  const plotTimes = span > 0 && times.every((t, i) => Number.isFinite(t) && (!i || t >= times[i - 1]));
  for (const [field, color] of [["temperature", "#71f1ce"], ["humidity", "#91bbff"]]) {
    const values = chartHistory.map(sample => sample[field]);
    const low = Math.min(...values), high = Math.max(...values);
    ctx.strokeStyle = color;
    ctx.fillStyle = color;
    ctx.beginPath();
    values.forEach((value, index) => {
      const fraction = plotTimes ? (times[index] - times[0]) / span : index / Math.max(values.length - 1, 1);
      const x = 3 + (width - 6) * fraction;
      const y = low === high ? height / 2 : height - 10 - (height - 20) * (value - low) / (high - low);
      if (!index && values.length === 1) {
        ctx.arc(x, y, 3, 0, Math.PI * 2);
        ctx.fill();
      } else if (!index || times[index] - times[index - 1] > 7000) {
        ctx.moveTo(x, y);
      } else {
        ctx.lineTo(x, y);
      }
    });
    ctx.stroke();
  }
}

function showRange(id, samples, field) {
  const values = samples.map(sample => sample[field]);
  text(id, values.length ? "最低 " + Math.min(...values).toFixed(1) + " · 最高 " + Math.max(...values).toFixed(1) : "等待有效样本");
}

function render(data) {
  const sample = data.latest;
  online = data.connected;
  pending = ["queued", "running"].includes(data.sync?.state);
  if (!online) status("offline", "开发板离线");
  else if (data.sensor === "error") status("error", data.stale ? "采集失败 · 过期" : "采集失败");
  else if (data.stale) status("stale", "数据过期");
  else if (data.sensor === "ok") status("ok", "实时采集");
  else status("waiting", "等待数据");
  text("temperature", sample ? sample.temperature.toFixed(1) : "—");
  text("humidity", sample ? sample.humidity.toFixed(1) : "—");
  text("received", receivedTime(sample?.received_at));
  text("age", data.age_seconds === null ? "—" : Math.floor(data.age_seconds) + " 秒前" + (data.stale ? " · 过期" : ""));
  text("sequence", data.sequence ?? "—");
  text("sensor", !online ? "串口已断开" : data.sensor === "error" ? (errorNames[data.error] || "采集失败") : data.sensor === "ok" ? (data.stale ? "等待新样本" : "采集正常") : "等待采集");
  text("port", data.port + " · 115200");
  const key = data.history.length + ":" + (sample?.received_at ?? "") + ":" + (sample?.sequence ?? "");
  if (key !== chartKey) {
    chartKey = key;
    chartHistory = data.history;
    el("empty-chart").hidden = Boolean(chartHistory.length);
    text("sample-count", chartHistory.length + " / " + data.history_limit + " 样本");
    text("start-time", receivedTime(chartHistory[0]?.received_at, true));
    text("end-time", receivedTime(sample?.received_at, true));
    showRange("temp-range", chartHistory, "temperature");
    showRange("hum-range", chartHistory, "humidity");
    drawChart();
  }
  if (!posting) {
    const confirmed = data.sync?.state === "ok";
    el("sync-feedback").dataset.state = actionError ? "error" : confirmed ? "ok" : pending || !data.sync ? "" : "error";
    text("sync-feedback", actionError || (confirmed ? data.sync.detail + " · " + receivedTime(data.sync.applied_at) : data.sync?.detail || (online ? "将使用电脑的本地日期和时间。" : "连接开发板后可校时。")));
  }
  buttonState();
}

async function request(url, options = {}) {
  const abort = new AbortController();
  const timer = setTimeout(() => abort.abort(), 2100);
  try {
    const response = await fetch(url, {...options, signal: abort.signal, cache: "no-store"});
    return [response, await response.json()];
  } finally {
    clearTimeout(timer);
  }
}

async function refresh() {
  const started = performance.now();
  const version = actionVersion;
  try {
    const [response, data] = await request("/api/data");
    if (!response.ok) throw new Error("HTTP request failed");
    if (version === actionVersion && !posting) render(data);
  } catch {
    online = false;
    status("offline", "网页连接中断");
    text("sensor", "无法查询上位机");
    text("age", "—");
    text("sync-feedback", "无法连接上位机，正在重试。");
    el("sync-feedback").dataset.state = "error";
    buttonState();
  } finally {
    setTimeout(refresh, Math.max(0, 1000 - (performance.now() - started)));
  }
}

syncButton.addEventListener("click", async () => {
  if (syncButton.disabled) return;
  actionVersion += 1;
  posting = true;
  actionError = "";
  text("sync-feedback", "正在提交校时请求…");
  el("sync-feedback").dataset.state = "";
  buttonState();
  try {
    const [response, result] = await request("/api/sync", {method: "POST", headers: {"X-Env-Station": "sync"}});
    pending = response.status === 202 || response.status === 409;
    if (!pending) actionError = result.detail || "校时请求失败";
    text("sync-feedback", result.detail || actionError);
  } catch {
    actionError = "校时请求的 HTTP 回复未收到，请查看后续状态。";
    text("sync-feedback", actionError);
  } finally {
    posting = false;
    if (actionError) el("sync-feedback").dataset.state = "error";
    buttonState();
  }
});

new ResizeObserver(drawChart).observe(canvas.parentElement);
refresh();
