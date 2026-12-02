"use strict";

const byId = (id) => document.getElementById(id);
const fields = ["temperature", "humidity"];
const colors = {temperature: "#73ead2", humidity: "#92baff"};
const number = (value) => value == null ? "—" : value.toFixed(1);
const shortTime = (sample) => sample?.received_at.slice(11) ?? "—";
let displayedHistory = [];
let posting = false;

function draw(id, history, series, grid = false) {
  const canvas = byId(id);
  const {width, height} = canvas.getBoundingClientRect();
  const density = window.devicePixelRatio || 1;
  canvas.width = Math.round(width * density);
  canvas.height = Math.round(height * density);
  const ctx = canvas.getContext("2d");
  ctx.scale(density, density);

  if (grid) {
    ctx.strokeStyle = "#344955";
    ctx.setLineDash([3, 5]);
    for (const fraction of [.2, .5, .8]) {
      ctx.beginPath();
      ctx.moveTo(0, height * fraction);
      ctx.lineTo(width, height * fraction);
      ctx.stroke();
    }
    ctx.setLineDash([]);
  }
  if (!history.length || width < 6 || height < 10) return;

  const times = history.map((sample) => Date.parse(sample.received_at));
  const duration = times.at(-1) - times[0];
  for (const field of series) {
    const values = history.map((sample) => sample[field]);
    const minimum = Math.min(...values), maximum = Math.max(...values);
    ctx.strokeStyle = ctx.fillStyle = colors[field];
    ctx.lineWidth = 2;
    ctx.lineJoin = ctx.lineCap = "round";
    ctx.setLineDash(grid && field === "humidity" ? [5, 5] : []);
    ctx.beginPath();
    values.forEach((value, index) => {
      const x = 3 + (width - 6) * (duration ? (times[index] - times[0]) / duration :
        index / Math.max(1, values.length - 1));
      const ratio = maximum === minimum ? .5 : (value - minimum) / (maximum - minimum);
      const y = 5 + (height - 10) * (1 - ratio);
      if (values.length === 1) {
        ctx.arc(x, y, 2.5, 0, 2 * Math.PI);
        ctx.fill();
      } else if (index === 0) {
        ctx.moveTo(x, y);
      } else {
        ctx.lineTo(x, y);
      }
    });
    ctx.stroke();
  }
}

function drawCharts() {
  for (const field of fields) draw(field + "-chart", displayedHistory, [field]);
  draw("trend-chart", displayedHistory, fields, true);
}

function render(data) {
  const {connected, stale, latest, history, sync} = data;
  const sensorError = data.sensor_status === "error";
  const waiting = data.sensor_status === "waiting";
  const ready = connected && !stale && !sensorError && !waiting;
  const connection = byId("connection");
  connection.dataset.tone = ready ? "ok" : (!connected || sensorError) ? "error" : "waiting";
  connection.textContent = !connected ? "串口断开 · 等待重连" : ready ?
    data.port + " 已连接 · 每秒刷新" : data.port + " 已连接 · " +
    (sensorError ? "采集失败" : waiting ? "等待采集" : "数据已过期");

  for (const field of fields) {
    byId(field).textContent = number(latest?.[field]);
    const series = history.map((sample) => sample[field]);
    const min = series.length ? Math.min(...series) : null;
    const max = series.length ? Math.max(...series) : null;
    byId(field + "-range").textContent = "最低 " + number(min) + "　最高 " + number(max);
  }
  displayedHistory = history;
  drawCharts();
  byId("chart-empty").hidden = history.length > 0;
  byId("samples").textContent = history.length + " / 180 个样本";
  byId("range-start").textContent = shortTime(history[0]);
  byId("range-end").textContent = shortTime(history.at(-1));
  byId("received").textContent = latest?.received_at.replace("T", " ") ?? "—";
  byId("sequence").textContent = latest?.sequence ?? "—";
  const errors = {2: "应答超时", 3: "脉冲异常", 4: "校验失败"};
  byId("sensor").textContent = !connected ? "串口已断开" : sensorError ?
    (errors[data.sensor_error] ?? "采集失败") + "（" + data.sensor_error + "）" :
    waiting ? "等待采集" : stale ? "暂无新采样" : "采集正常";
  byId("freshness").textContent = !latest ? "尚无样本" : stale ?
    (data.age_seconds == null ? "已过期 · 等待新采集" : "已过期 · " + data.age_seconds + " 秒前") :
    data.age_seconds + " 秒前";

  byId("sync-button").disabled = posting || !connected || sync.status === "pending";
  if (!posting) {
    const messages = {
      idle: connected ? "等待校时" : "等待串口连接",
      pending: "校时已排队，等待开发板确认…",
      ok: "开发板已确认校时 · " + sync.time,
      error: sync.message,
    };
    byId("sync-status").textContent = messages[sync.status];
  }
}

async function refresh() {
  try {
    const response = await fetch("/api/data", {cache: "no-store", signal: AbortSignal.timeout(3000)});
    if (!response.ok) throw new Error();
    render(await response.json());
  } catch {
    byId("connection").dataset.tone = "error";
    byId("connection").textContent = "上位机无法访问 · 已暂停更新";
    byId("sensor").textContent = "状态未知";
    byId("freshness").textContent = "无法确认";
    byId("sync-button").disabled = true;
    if (!posting) byId("sync-status").textContent = "等待上位机恢复连接";
  }
}

byId("sync-button").addEventListener("click", async () => {
  posting = true;
  byId("sync-button").disabled = true;
  byId("sync-status").textContent = "正在提交校时请求…";
  try {
    const response = await fetch("/api/sync", {method: "POST", signal: AbortSignal.timeout(3000)});
    const result = await response.json();
    if (!response.ok) throw new Error(result.error);
    byId("sync-status").textContent = "校时已排队，等待开发板确认…";
  } catch (error) {
    byId("sync-status").textContent = error.message || "无法提交校时请求";
  } finally {
    posting = false;
  }
});

window.addEventListener("resize", drawCharts);
async function poll() {
  await refresh();
  setTimeout(poll, 1000);
}
poll();
