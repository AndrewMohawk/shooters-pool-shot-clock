import { Capacitor } from '@capacitor/core'
import {
  BleClient,
  dataViewToText,
  textToDataView,
  type BleDevice,
} from '@capacitor-community/bluetooth-le'
import '@fontsource/barlow-condensed/500.css'
import '@fontsource/barlow-condensed/600.css'
import '@fontsource/barlow-condensed/700.css'
import '@fontsource/barlow-condensed/800.css'
import '@fontsource/share-tech-mono/400.css'
import './style.css'

const UUID = {
  service: '8f26a6e0-1f2d-4f99-a6d3-73b4c2e10000',
  command: '8f26a6e0-1f2d-4f99-a6d3-73b4c2e10001',
  state: '8f26a6e0-1f2d-4f99-a6d3-73b4c2e10002',
  config: '8f26a6e0-1f2d-4f99-a6d3-73b4c2e10003',
  history: '8f26a6e0-1f2d-4f99-a6d3-73b4c2e10004',
} as const

type ClockState = {
  shot: 'ready' | 'running' | 'paused' | 'expired'
  remaining: number
  game: 'idle' | 'running' | 'paused'
  gameSeconds: number
  sleep: boolean
  gameDetected: boolean
}

type ClockConfig = {
  duration: number
  expiryFlash: boolean
  resetFlash: boolean
  shotBrightness: number
  gameBrightness: number
  autoSleepMinutes: number
  welcome?: string
  scrollMs?: number
  anim?: number
}

type GameHistory = {
  completedGames: number
  totalSeconds: number
  averageSeconds: number
  lastGameSeconds: number
  recentSeconds: number[]
}

const $ = <T extends HTMLElement>(selector: string, kind?: { new(): T }) => {
  const element = document.querySelector<T>(selector)
  if (!element || (kind && !(element instanceof kind))) throw new Error(`Missing UI element: ${selector}`)
  return element
}

const controls = [...document.querySelectorAll<HTMLButtonElement>('.requires-connection')]
let device: BleDevice | undefined
let connected = false
let initialized = false
let operationInFlight = false
let scanInFlight = false
let autoReconnectEnabled = true
let reconnectTimer: number | undefined
let historyAvailable = false
let currentState: ClockState = {
  shot: 'ready',
  remaining: 30,
  game: 'idle',
  gameSeconds: 0,
  sleep: false,
  gameDetected: false,
}
const emptyHistory: GameHistory = {
  completedGames: 0,
  totalSeconds: 0,
  averageSeconds: 0,
  lastGameSeconds: 0,
  recentSeconds: [],
}

function setStatus(title: string, message: string, error = false) {
  $('#statusTitle').textContent = title
  $('#statusMessage').textContent = message
  $('.status-card').classList.toggle('error', error)
}

function setConnected(value: boolean) {
  connected = value
  $('#connectButton').classList.toggle('connected', value)
  $('#connectLabel').textContent = value ? 'Connected' : 'Connect'
  controls.forEach((control) => { control.disabled = !value })
  $('#saveState').textContent = value ? 'Live' : 'Not connected'
  $('#historySync').textContent = value
    ? historyAvailable ? 'Stored on clock' : 'Firmware update required'
    : 'Clock offline'
  if (!value) setStatus('Clock disconnected', 'Tap Connect to choose the clock again.')
}

function formatGame(totalSeconds: number) {
  const minutes = Math.floor(totalSeconds / 60)
  const seconds = totalSeconds % 60
  return `${String(minutes).padStart(2, '0')}:${String(seconds).padStart(2, '0')}`
}

function renderState(next: Partial<ClockState>) {
  currentState = { ...currentState, ...next }
  $('#shotDigits').textContent = String(currentState.remaining).padStart(2, '0')
  $('#gameDigits').textContent = formatGame(currentState.gameSeconds)
  $('#shotState').textContent = currentState.sleep ? 'Sleeping' : currentState.shot
  $('#gameState').textContent = currentState.gameDetected ? currentState.game : 'Display offline'

  const clocksRunning = currentState.shot === 'running' || currentState.game === 'running'
  const clocksPaused = currentState.shot === 'paused' || currentState.game === 'paused'
  $('#pauseLabel').textContent = clocksRunning ? 'Pause both' : clocksPaused ? 'Resume both' : 'Play / pause'
  $('#sleepLabel').textContent = currentState.sleep ? 'Wake displays' : 'Displays off'
  $('#scoreboard').classList.toggle('sleeping', currentState.sleep)
  $('#scoreboard').classList.remove('updated')
  requestAnimationFrame(() => $('#scoreboard').classList.add('updated'))
}

const welcomeText = $('#welcomeText', HTMLInputElement)
const scrollSpeed = $('#scrollSpeed', HTMLInputElement)
const settingsPanel = $('.settings-panel', HTMLDetailsElement)
const preview = $('#welcomePreview', HTMLCanvasElement)
const animation = $('#animation', HTMLSelectElement)
const animationPreview = $('#animationPreview', HTMLCanvasElement)
let previewTimer: number | undefined
let animationTimer: number | undefined
let saving = false
let savedConfig: ClockConfig | undefined

function scrollInterval() { return 600 - Number(scrollSpeed.value) }

// Match WelcomeMessage::layout, including the half-height strokes of M and W.
function previewColumns(text: string) {
  const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-'
  const masks = [
    0x77,0x7C,0x39,0x5E,0x79,0x71,0x3D,0x76,0x06,0x1E,0x75,0x38,0,
    0x54,0x3F,0x73,0x67,0x50,0x6D,0x78,0x3E,0x1C,0,0x76,0x6E,0x5B,
    0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F,0x40,
  ]
  const result = [0,0,0]
  for (const c of text) {
    if (c === 'W') result.push(0x3C,0x1E)
    else if (c === 'M') result.push(0x33,0x27)
    else result.push(masks[alphabet.indexOf(c)] ?? 0)
  }
  return [...result,0,0,0,0,0]
}

function idleFrame(step: number, effect = animation.value): number[] {
  const ring = [3,6,12,24,48,33]
  switch (effect) {
    case '1': {
      const path = [0x0100,0x0001,0x0002,0x0004,0x0008,0x0800,0x1000,0x2000]
      const pair = path[step%8] | path[(step+1)%8] | path[(step+2)%8]
      return [pair >> 8, pair & 255]
    }
    case '2': {
      const bars = [1,64,8,64], i = Math.floor(step/2)
      return [bars[i%4],bars[(i+2)%4]]
    }
    case '3': {
      const pos = step%12, mask = (1 << (1 + Math.min(pos,12-pos))) - 1
      return [mask,mask]
    }
    case '4': {
      const seconds = Math.round(Math.max(5, Math.min(99, Number($('#duration', HTMLInputElement).value))))
      return previewColumns(String(seconds).padStart(2, '0')).slice(3,5)
    }
    case '5': return [0,0]
    default: return [ring[step%6],ring[5-step%6]]
  }
}

function drawDisplay(canvas: HTMLCanvasElement, masks: number[]) {
  const ctx = canvas.getContext('2d')
  if (!ctx) return
  const segments = [[13,10,53,10],[58,16,58,50],[58,62,58,96],
    [13,102,53,102],[8,62,8,96],[8,16,8,50],[13,56,53,56]]
  ctx.clearRect(0,0,canvas.width,canvas.height)
  ctx.lineWidth = 9
  masks.forEach((mask,i) => {
    const x = 72*i + 3
    segments.forEach(([x1,y1,x2,y2], bit) => {
      ctx.strokeStyle = mask & (1 << bit) ? '#ff663a' : '#301e17'
      ctx.beginPath()
      ctx.moveTo(x+x1,y1)
      ctx.lineTo(x+x2,y2)
      ctx.stroke()
    })
  })
}

function refreshPreview() {
  window.clearInterval(previewTimer)
  window.clearInterval(animationTimer)
  $('#welcomeCount').textContent = `${welcomeText.value.length} / 24`
  const ms = scrollInterval()
  $('#scrollRate').textContent = `${(1000 / ms).toFixed(1)} / s`
  const random = animation.value === '6'
  $('#randomHint').hidden = !random
  if (!settingsPanel.open || document.hidden || $('.welcome-settings').hidden) return
  const columns = previewColumns(welcomeText.value.trim().toUpperCase())
  let first = 3
  function draw() {
    drawDisplay(preview, columns.slice(first,first+4))
    first = (first + 1) % (columns.length - 3)
  }
  let effect = animation.value
  let remaining: string[] = []
  let started = performance.now()
  const animate = () => {
    const now = performance.now()
    if (random && (effect === '6' || now - started >= 4000)) {
      if (!remaining.length) remaining = ['0','1','2','3']
      const choices = remaining.filter(id => id !== effect)
      effect = choices[Math.floor(Math.random() * choices.length)]
      remaining = remaining.filter(id => id !== effect)
      started = now
    }
    drawDisplay(animationPreview, idleFrame(Math.floor((now - started) / 95), effect))
  }
  draw()
  animate()
  if (!window.matchMedia('(prefers-reduced-motion: reduce)').matches) {
    previewTimer = window.setInterval(draw, ms)
    if (random || Number(animation.value) < 4) animationTimer = window.setInterval(animate, 95)
  }
}

function renderConfig(config: ClockConfig) {
  if (saving) return
  savedConfig = config
  $('.welcome-settings').hidden = config.welcome === undefined || config.scrollMs === undefined
  welcomeText.value = config.welcome ?? 'WELCOME SHOOTERS'
  welcomeText.setCustomValidity('')
  $('#animationField').hidden = config.anim === undefined
  animation.value = String(config.anim ?? 6)
  scrollSpeed.value = String(600 - (config.scrollMs ?? 190))
  refreshPreview()
  $('#duration', HTMLInputElement).value = String(config.duration)
  $('#expiryFlash', HTMLInputElement).checked = config.expiryFlash
  $('#resetFlash', HTMLInputElement).checked = config.resetFlash
  $('#shotBrightness', HTMLInputElement).value = String(config.shotBrightness)
  $('#gameBrightness', HTMLInputElement).value = String(config.gameBrightness)
  $('#autoSleep', HTMLSelectElement).value = String(config.autoSleepMinutes)
  updateRangeLabels()
}

function renderHistory(history: GameHistory) {
  const completedGames = Math.max(0, Math.trunc(history.completedGames))
  const hasGames = completedGames > 0
  $('#historyCount').textContent = String(completedGames)
  $('#historyAverage').textContent = hasGames ? formatGame(history.averageSeconds) : '--:--'
  $('#historyLast').textContent = hasGames ? formatGame(history.lastGameSeconds) : '--:--'
  $('#historySummary').textContent = hasGames
    ? `Based on ${completedGames} completed ${completedGames === 1 ? 'game' : 'games'}.`
    : 'Reset a completed game to add its time.'

  const recentList = $('#recentGames', HTMLOListElement)
  recentList.replaceChildren()
  for (const seconds of history.recentSeconds.slice(0, 5)) {
    const item = document.createElement('li')
    item.textContent = formatGame(seconds)
    recentList.append(item)
  }
  recentList.classList.toggle('empty', history.recentSeconds.length === 0)
  if (history.recentSeconds.length === 0) {
    const item = document.createElement('li')
    item.textContent = 'No completed games yet'
    recentList.append(item)
  }
}

function parseJson<T>(value: DataView): T {
  return JSON.parse(dataViewToText(value)) as T
}

function errorMessage(error: unknown) {
  return error instanceof Error ? error.message : String(error)
}

async function initializeBluetooth() {
  if (initialized) return
  await BleClient.initialize({ androidNeverForLocation: true })
  await BleClient.setDisplayStrings({
    scanning: 'Looking for Shooters Pool Shot Clock…',
    cancel: 'Cancel',
    availableDevices: 'Available clocks',
    noDeviceFound: 'No Shooters Pool Shot Clock found',
  })
  initialized = true
}

function disconnected() {
  device = undefined
  setConnected(false)
  if (autoReconnectEnabled) {
    setStatus('Reconnecting…', 'Looking for the last Shooters pool shot clock.')
    window.clearTimeout(reconnectTimer)
    reconnectTimer = window.setTimeout(() => { void autoConnect(true) }, 1500)
  }
}

async function connectTo(selected: BleDevice) {
  setStatus('Connecting…', selected.name || 'Opening the Bluetooth link.')
  await BleClient.connect(selected.deviceId, disconnected, { timeout: 15000 })
  device = selected
  historyAvailable = false

  await Promise.all([
    BleClient.startNotifications(selected.deviceId, UUID.service, UUID.state, (value) => {
      try { renderState(parseJson<ClockState>(value)) }
      catch (error) { setStatus('State update failed', errorMessage(error), true) }
    }),
    BleClient.startNotifications(selected.deviceId, UUID.service, UUID.config, (value) => {
      try { renderConfig(parseJson<ClockConfig>(value)) }
      catch (error) { setStatus('Settings update failed', errorMessage(error), true) }
    }),
  ])

  const [state, config] = await Promise.all([
    BleClient.read(selected.deviceId, UUID.service, UUID.state),
    BleClient.read(selected.deviceId, UUID.service, UUID.config),
  ])
  renderState(parseJson<ClockState>(state))
  renderConfig(parseJson<ClockConfig>(config))

  try {
    await BleClient.startNotifications(selected.deviceId, UUID.service, UUID.history, (value) => {
      try { renderHistory(parseJson<GameHistory>(value)) }
      catch (error) { setStatus('History update failed', errorMessage(error), true) }
    })
    renderHistory(parseJson<GameHistory>(
      await BleClient.read(selected.deviceId, UUID.service, UUID.history),
    ))
    historyAvailable = true
  } catch {
    renderHistory(emptyHistory)
  }

  localStorage.setItem('shooters-device-id', selected.deviceId)
  localStorage.setItem('shooters-device-name', selected.name || 'Shooters Pool Shot Clock')
  setConnected(true)
  setStatus('Clock connected', 'Controls and display status are live.')
}

async function savedDevice(): Promise<BleDevice | undefined> {
  const deviceId = localStorage.getItem('shooters-device-id')
  if (!deviceId) return undefined
  const name = localStorage.getItem('shooters-device-name') || 'Shooters Pool Shot Clock'

  try {
    const known = await BleClient.getDevices([deviceId])
    if (known.length > 0) return known[0]
  } catch {
    // Android can reconnect directly using its saved MAC address.
  }

  return Capacitor.getPlatform() === 'android' ? { deviceId, name } : undefined
}

async function scanForClock(): Promise<BleDevice | undefined> {
  if (scanInFlight) return undefined
  scanInFlight = true
  let resolveResult: (value: BleDevice | undefined) => void = () => undefined
  const result = new Promise<BleDevice | undefined>((resolve) => { resolveResult = resolve })

  try {
    await BleClient.requestLEScan({ services: [UUID.service] }, (scan) => {
      const advertisedName = scan.localName || scan.device.name || ''
      if (!advertisedName || advertisedName.toLowerCase().startsWith('shooters')) {
        resolveResult({ ...scan.device, name: advertisedName || 'Shooters Pool Shot Clock' })
      }
    })
    const timeout = window.setTimeout(() => resolveResult(undefined), 12000)
    const selected = await result
    window.clearTimeout(timeout)
    return selected
  } finally {
    try { await BleClient.stopLEScan() } catch { /* Scan may already be stopped. */ }
    scanInFlight = false
  }
}

async function findClock(): Promise<BleDevice | undefined> {
  try {
    const alreadyConnected = await BleClient.getConnectedDevices([UUID.service])
    if (alreadyConnected.length > 0) return alreadyConnected[0]
  } catch {
    // Continue with a foreground scan when the platform has no cached device.
  }

  return scanForClock()
}

async function autoConnect(reconnecting = false) {
  if (operationInFlight) return
  autoReconnectEnabled = true
  operationInFlight = true
  try {
    await initializeBluetooth()
    $('#connectLabel').textContent = 'Finding…'
    setStatus(reconnecting ? 'Reconnecting…' : 'Finding your clock…', 'Scanning for the SHOOTERS Bluetooth service. No pairing dialog is required.')
    const remembered = await savedDevice()
    if (remembered) {
      try {
        await connectTo(remembered)
        return
      } catch {
        localStorage.removeItem('shooters-device-id')
        localStorage.removeItem('shooters-device-name')
        try { await BleClient.disconnect(remembered.deviceId) } catch { /* Continue with discovery. */ }
      }
    }
    const selected = await findClock()
    if (!selected) throw new Error('No nearby Shooters Pool Shot Clock was found. Make sure the clock is powered and try again.')
    await connectTo(selected)
  } catch (error) {
    setConnected(false)
    const message = errorMessage(error)
    setStatus('Could not connect', message, true)
  } finally {
    operationInFlight = false
    $('#connectLabel').textContent = connected ? 'Connected' : 'Find clock'
  }
}

async function disconnect() {
  if (!device) return
  autoReconnectEnabled = false
  try { await BleClient.disconnect(device.deviceId) }
  finally {
    device = undefined
    setConnected(false)
  }
}

async function send(command: string, confirmation?: string) {
  if (!connected || !device) return
  try {
    await BleClient.write(device.deviceId, UUID.service, UUID.command, textToDataView(command))
    if (confirmation) setStatus('Command sent', confirmation)
  } catch (error) {
    setStatus('Command failed', errorMessage(error), true)
  }
}

async function saveSettings() {
  if (!connected || !device || !savedConfig || saving) return
  const id = device.deviceId
  const message = welcomeText.value.trim().toUpperCase()
  const interval = scrollInterval()
  const supportsWelcome = !$('.welcome-settings').hidden
  if (supportsWelcome && !/^[A-Z0-9 -]{1,24}$/.test(message)) {
    welcomeText.setCustomValidity('Enter 1–24 letters, numbers, spaces or hyphens.')
    welcomeText.reportValidity()
    return
  }
  const durationInput = $('#duration', HTMLInputElement)
  const duration = Math.round(Math.max(5, Math.min(99, Number(durationInput.value))))
  durationInput.value = String(duration)
  const changes: [string, Partial<ClockConfig>][] = [
    ['d', {duration}],
    ['ef', {expiryFlash: $('#expiryFlash', HTMLInputElement).checked}],
    ['rf', {resetFlash: $('#resetFlash', HTMLInputElement).checked}],
    ['sb', {shotBrightness: Number($('#shotBrightness', HTMLInputElement).value)}],
    ['gb', {gameBrightness: Number($('#gameBrightness', HTMLInputElement).value)}],
    ['as', {autoSleepMinutes: Number($('#autoSleep', HTMLSelectElement).value)}],
  ]
  if (supportsWelcome) changes.push(['m', {welcome: message, scrollMs: interval}])
  if (savedConfig.anim !== undefined) changes.push(['an', {anim: Number(animation.value)}])

  const button = $('#saveButton', HTMLButtonElement)
  button.disabled = true
  saving = true
  $('#saveState').textContent = 'Saving…'
  try {
    const read = async () => parseJson<ClockConfig>(await BleClient.read(id, UUID.service, UUID.config))
    let actual = await read()
    for (const [key, desired] of changes) {
      const matches = () => Object.entries(desired).every(([k,v]) => actual[k as keyof ClockConfig] === v)
      if (matches()) continue
      const value = key === 'm' ? `${interval}:${message}` : Number(Object.values(desired)[0])
      await BleClient.write(id, UUID.service, UUID.command, textToDataView(`${key}=${value}`))
      // A BLE write is acknowledged before the firmware's main loop applies it.
      for (let attempt = 0; attempt < 5; ++attempt) {
        await new Promise(resolve => window.setTimeout(resolve, 75))
        actual = await read()
        if (matches()) break
      }
      if (!matches()) throw new Error('The clock did not confirm the change. Please try again.')
    }
    saving = false
    renderConfig(actual)
    $('#saveState').textContent = 'Saved'
    setStatus('Settings saved', 'The clock will remember them after power is removed.')
  } catch (error) {
    $('#saveState').textContent = 'Save failed'
    setStatus('Could not save settings', errorMessage(error), true)
  } finally {
    saving = false
    button.disabled = !connected
  }
}

function updateRangeLabels() {
  $('#shotBrightnessValue').textContent = `${$('#shotBrightness', HTMLInputElement).value}%`
  $('#gameBrightnessValue').textContent = `${$('#gameBrightness', HTMLInputElement).value} / 15`
}

$('#connectButton').addEventListener('click', () => connected ? disconnect() : autoConnect())
$('#shotButton').addEventListener('click', () => send('s', 'The next shot has started.'))
$('#pauseButton').addEventListener('click', () => send('p', 'Both clocks were toggled.'))
$('#resetButton').addEventListener('click', () => send('r', 'Both clocks were reset.'))
$('#sleepButton').addEventListener('click', () => send(currentState.sleep ? 'w' : 'z', currentState.sleep ? 'Displays are awake.' : 'Displays are off.'))
$('#saveButton').addEventListener('click', saveSettings)
$('#shotBrightness').addEventListener('input', updateRangeLabels)
$('#gameBrightness').addEventListener('input', updateRangeLabels)
welcomeText.addEventListener('input', () => {
  welcomeText.setCustomValidity('')
  refreshPreview()
})
scrollSpeed.addEventListener('input', refreshPreview)
animation.addEventListener('change', refreshPreview)
$('#duration').addEventListener('input', refreshPreview)
settingsPanel.addEventListener('toggle', refreshPreview)
document.addEventListener('visibilitychange', refreshPreview)

renderState(currentState)
renderHistory(emptyHistory)
refreshPreview()
updateRangeLabels()
setStatus('Ready to connect', Capacitor.isNativePlatform() ? 'Turn on the clock, then choose Connect.' : 'Use the native iOS or Android build for Bluetooth control.')
if (Capacitor.isNativePlatform()) void autoConnect()
