import { SmoothieChart, TimeSeries } from "smoothie";
import "./style.css";

// Get DOM elements
const btnConnect = document.getElementById("connect");
const btnDisconnect = document.getElementById("disconnect");
const statusText = document.getElementById("statusText");

const currentTemp = document.getElementById("currentTemp");
const currentPot = document.getElementById("currentPot");
const currentServo = document.getElementById("currentServo");
const currentMotor = document.getElementById("currentMotor");

// Global variables
let port = null;
let reader = null;
let latestValues = {
  temp: 0,
  pot: 0,
  servo: 0,
  motor: 0
};

// Create charts with different colors
function makeChart(canvasId, color, minValue, maxValue, label) {
  const chart = new SmoothieChart({
    millisPerPixel: 20,
    interpolation: "linear",
    grid: {
      fillStyle: "#ffffff",
      strokeStyle: "#e0e0e0",
      millisPerLine: 2000,
      verticalSections: 4,
    },
    labels: {
      fillStyle: "#333333",
      fontSize: 12,
    },
    tooltip: true,
    minValue: minValue,
    maxValue: maxValue,
    timestampFormatter: SmoothieChart.timeFormatter,
  });

  const canvas = document.getElementById(canvasId);
  chart.streamTo(canvas, 500);

  const series = new TimeSeries();
  chart.addTimeSeries(series, {
    lineWidth: 3,
    strokeStyle: color,
    fillStyle: color + "20", // Add transparency
  });

  return series;
}

// Create all charts
const sTemp = makeChart("chartTemp", "#e74c3c", -50, 50, "Temperature");
const sPot = makeChart("chartPot", "#3498db", 0, 4200, "Potentiometer");
const sServo = makeChart("chartServo", "#2ecc71", 0, 180, "Servo");
const sMotor = makeChart("chartMotor", "#f39c12", 0, 255, "Motor");

// Update charts periodically
setInterval(() => {
  const now = Date.now();
  sTemp.append(now, latestValues.temp);
  sPot.append(now, latestValues.pot);
  sServo.append(now, latestValues.servo);
  sMotor.append(now, latestValues.motor);

  // Update current value displays
  currentTemp.textContent = `Current: ${latestValues.temp.toFixed(1)} \u00B0C`;
  currentPot.textContent = `Current: ${latestValues.pot} ADC`;
  currentServo.textContent = `Current: ${latestValues.servo}\u00B0`;
  currentMotor.textContent = `Current: ${latestValues.motor} PWM`;
}, 100);

// Connect button handler
btnConnect.addEventListener("click", async () => {
  try {
    // Verify Web Serial support
    if (!("serial" in navigator)) {
      alert("This browser does not support Web Serial. Use Chrome or Edge.");
      return;
    }

    // Try previously authorized ports first
    const prevPorts = await navigator.serial.getPorts();
    if (prevPorts && prevPorts.length === 1) {
      port = prevPorts[0];
    } else {
      // Filter common MCU adapters to make the picker clearer
      const filters = [
        { usbVendorId: 0x0483 }, // STMicroelectronics (ST‑LINK VCP)
        { usbVendorId: 0x1A86 }, // CH340
        { usbVendorId: 0x10C4 }, // Silicon Labs CP210x
        { usbVendorId: 0x2341 }, // Arduino
      ];
      port = await navigator.serial.requestPort({ filters });
    }

    await port.open({ baudRate: 115200 });

    statusText.textContent = "Connected";
    statusText.classList.add("connected");
    btnConnect.disabled = true;
    btnDisconnect.disabled = false;

    // Start reading data
    readSerialData();
  } catch (err) {
    // Gracefully handle canceling the port picker or no devices
    if (err && (err.name === "NotFoundError" || /No port selected/i.test(err.message))) {
      statusText.textContent = "No device selected or detected — check drivers in Device Manager.";
      statusText.classList.remove("connected");
      btnConnect.disabled = false;
      btnDisconnect.disabled = true;
      return;
    }
    // Handle busy/permission issues
    if (err && (/Failed to open/i.test(err.message) || err.name === "NetworkError")) {
      statusText.textContent = "Port busy or access denied — close other apps.";
      alert("Port busy or access denied. Close other apps using the COM port.");
      console.error(err);
      return;
    }
    alert("Error connecting to serial port: " + err.message);
    console.error(err);
  }
});

// Disconnect button handler
btnDisconnect.addEventListener("click", async () => {
  if (reader) {
    await reader.cancel();
    reader = null;
  }

  if (port) {
    await port.close();
    port = null;
  }

  statusText.textContent = "Disconnected";
  statusText.classList.remove("connected");
  btnConnect.disabled = false;
  btnDisconnect.disabled = true;
});

// Read serial data function
async function readSerialData() {
  const decoder = new TextDecoder();
  let buffer = "";

  while (port && port.readable) {
    reader = port.readable.getReader();
    try {
      while (true) {
        const { value, done } = await reader.read();
        if (done) break;
        if (!value) continue;

        // Accumulate and split on newline
        buffer += decoder.decode(value, { stream: true });
        const lines = buffer.split(/\r?\n/);
        buffer = lines.pop() ?? "";

        for (const line of lines) {
          if (!line) continue;

          // Parse the line format: "Temp: -33.0\u00B0C | Pot: 570 | Servo: 25\u00B0 | Motor: 0 | OFF"
          parseStatusLine(line);
        }
      }
    } catch (err) {
      console.error("Error reading serial data:", err);
      statusText.textContent = "Error: " + err.message;
      statusText.classList.remove("connected");
    } finally {
      // Flush remaining bytes
      const tail = decoder.decode();
      if (tail) buffer += tail;
      reader.releaseLock();
    }
  }
}

// Parse the status line from STM32
function parseStatusLine(line) {
  try {
    // Extract values using regex
    // Format: "Temp: -33.0\u00B0C | Pot: 570 | Servo: 25\u00B0 | Motor: 0 | OFF"
    
    const tempMatch = line.match(/Temp:\s*(-?\d+(?:\.\d+)?)/i);
    const potMatch = line.match(/Pot:\s*(\d+)/i);
    const servoMatch = line.match(/Servo:\s*(\d+)/i);
    const motorMatch = line.match(/Motor:\s*(\d+)/i);

    if (tempMatch) {
      latestValues.temp = parseFloat(tempMatch[1]);
    }
    if (potMatch) {
      latestValues.pot = parseInt(potMatch[1], 10);
    }
    if (servoMatch) {
      latestValues.servo = parseInt(servoMatch[1], 10);
    }
    if (motorMatch) {
      latestValues.motor = parseInt(motorMatch[1], 10);
    }

    console.log("Parsed:", latestValues);
  } catch (err) {
    console.error("Error parsing line:", line, err);
  }
}
