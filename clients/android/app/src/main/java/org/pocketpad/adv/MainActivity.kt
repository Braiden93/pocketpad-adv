package org.pocketpad.adv

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.hardware.input.InputManager
import android.os.Build
import android.os.Bundle
import android.os.CombinedVibration
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.os.VibrationEffect
import android.text.InputType
import android.view.Gravity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.TimeUnit
import kotlin.math.abs

class MainActivity : Activity(), InputManager.InputDeviceListener, SensorEventListener {

    private enum class GyroSource { CONTROLLER, PHONE, OFF }

    private val uiHandler = Handler(Looper.getMainLooper())
    private val bgExec = Executors.newSingleThreadExecutor()
    private var txExec: ScheduledExecutorService? = null

    private lateinit var inputManager: InputManager
    private lateinit var phoneSensorManager: SensorManager
    private var activeSensorManager: SensorManager? = null
    private var activeGamepad: InputDevice? = null

    private var gyroSource = GyroSource.CONTROLLER
    private var curMode = "ps3"
    @Volatile private var useUdp = true
    private var connected = false

    // Shared input state
    private val stateLock = Any()
    private var gpButtons = 0
    private var touchButtons = 0
    private var hatButtons = 0
    private var rawLx = 0f
    private var rawLy = 0f
    private var rawRx = 0f
    private var rawRy = 0f
    private var rawL2 = 0f
    private var rawR2 = 0f

    @Volatile private var imuActive = false
    @Volatile private var imuAx = StickMapper.IMU_NEUTRAL
    @Volatile private var imuAy = StickMapper.IMU_NEUTRAL
    @Volatile private var imuAz = StickMapper.IMU_Z_FLAT
    @Volatile private var imuGz = StickMapper.IMU_NEUTRAL

    // Telemetry
    @Volatile private var pingSentMs = 0L
    @Volatile private var pingToken = 0
    @Volatile private var rttMs = -1L
    @Volatile private var usbOk = false
    @Volatile private var playerLeds = 0
    @Volatile private var txCount = 0
    @Volatile private var lastHz = 0
    @Volatile private var lastLx = 128
    @Volatile private var lastLy = 128
    @Volatile private var lastRx = 128
    @Volatile private var lastRy = 128
    @Volatile private var lastL2 = 0
    @Volatile private var lastR2 = 0
    @Volatile private var curRumbleLarge = 0
    @Volatile private var curRumbleSmall = 0
    private var lastRumbleLargeSent = 0
    private var lastRumbleSmallSent = 0
    private var lastRumbleRefreshMs = 0L

    // UI references
    private lateinit var ipInput: EditText
    private lateinit var btnConnect: Button
    private lateinit var btnProto: Button
    private lateinit var btnMode: Button
    private lateinit var btnGyro: Button
    private lateinit var pillWs: TextView
    private lateinit var pillUsb: TextView
    private lateinit var pillHz: TextView
    private lateinit var ledViews: Array<TextView>
    private lateinit var txtPadName: TextView
    private lateinit var txtSticks: TextView
    private lateinit var txtImu: TextView

    private lateinit var wsClient: WsClient
    private lateinit var udpClient: UdpClient

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        inputManager = getSystemService(Context.INPUT_SERVICE) as InputManager
        phoneSensorManager = getSystemService(Context.SENSOR_SERVICE) as SensorManager

        wsClient = WsClient(
            onConnected = {
                connected = true
                uiHandler.post {
                    window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                    pillWs.text = "WS: Connected"
                    stylePill(pillWs, ok = true)
                    btnConnect.text = "Disconnect"
                }
                refreshModeAsync()
            },
            onDisconnected = { reason ->
                connected = false
                usbOk = false
                playerLeds = 0
                curRumbleLarge = 0
                curRumbleSmall = 0
                applyRumble(0, 0)
                uiHandler.post {
                    pillWs.text = "WS: $reason"
                    stylePill(pillWs, ok = false)
                    pillUsb.text = "USB: --"
                    stylePill(pillUsb, ok = false)
                    updateLedsUi(0)
                }
            },
            onStatusFrame = { usb, leds, rumbleLarge, rumbleSmall ->
                val ps = pingSentMs
                if (ps > 0L) {
                    rttMs = SystemClock.elapsedRealtime() - ps
                    pingSentMs = 0L
                }
                usbOk = usb
                playerLeds = leds
                curRumbleLarge = rumbleLarge
                curRumbleSmall = rumbleSmall
                applyRumble(rumbleLarge, rumbleSmall)
            }
        )

        udpClient = UdpClient(
            onConnected = {
                connected = true
                uiHandler.post {
                    window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                    pillWs.text = "UDP: Active"
                    stylePill(pillWs, ok = true)
                    btnConnect.text = "Disconnect"
                }
                refreshModeAsync()
            },
            onDisconnected = { reason ->
                connected = false
                usbOk = false
                playerLeds = 0
                curRumbleLarge = 0
                curRumbleSmall = 0
                applyRumble(0, 0)
                uiHandler.post {
                    pillWs.text = "UDP: $reason"
                    stylePill(pillWs, ok = false)
                    pillUsb.text = "USB: --"
                    stylePill(pillUsb, ok = false)
                    updateLedsUi(0)
                }
            },
            onStatusFrame = { usb, leds, rumbleLarge, rumbleSmall, tok ->
                if (tok != null && tok == pingToken && pingSentMs > 0L) {
                    rttMs = SystemClock.elapsedRealtime() - pingSentMs
                    pingSentMs = 0L
                }
                usbOk = usb
                playerLeds = leds
                curRumbleLarge = rumbleLarge
                curRumbleSmall = rumbleSmall
                applyRumble(rumbleLarge, rumbleSmall)
            }
        )

        val prefs = getSharedPreferences("pocketpad", Context.MODE_PRIVATE)
        useUdp = prefs.getBoolean("use_udp", true)

        buildUi()
        ipInput.setText(prefs.getString("host", "192.168.1.100"))

        refreshGamepad()
        startLoops()
    }

    override fun onResume() {
        super.onResume()
        inputManager.registerInputDeviceListener(this, uiHandler)
        refreshGamepad()
    }

    override fun onPause() {
        super.onPause()
        inputManager.unregisterInputDeviceListener(this)
        unregisterSensors()
        curRumbleLarge = 0
        curRumbleSmall = 0
        applyRumble(0, 0)
    }

    override fun onDestroy() {
        super.onDestroy()
        stopLoops()
        curRumbleLarge = 0
        curRumbleSmall = 0
        applyRumble(0, 0)
        wsClient.stop()
        udpClient.stop()
        bgExec.shutdownNow()
    }

    override fun onInputDeviceAdded(deviceId: Int) = refreshGamepad()
    override fun onInputDeviceRemoved(deviceId: Int) = refreshGamepad()
    override fun onInputDeviceChanged(deviceId: Int) = refreshGamepad()

    private fun buildUi() {
        val dp = resources.displayMetrics.density
        fun d(v: Int) = (v * dp).toInt()

        val root = ScrollView(this).apply {
            setBackgroundColor(Color.parseColor("#090D1A"))
            isFillViewport = true
        }
        val col = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(d(14), d(18), d(14), d(18))
        }
        root.addView(col)

        // Header row
        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val title = TextView(this).apply {
            text = "PocketPad-ADV"
            textSize = 20f
            setTypeface(null, Typeface.BOLD)
            setTextColor(Color.parseColor("#38BDF8"))
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        btnProto = makeSmallButton(if (useUdp) "UDP" else "WS", "#0F766E") {
            useUdp = !useUdp
            btnProto.text = if (useUdp) "UDP" else "WS"
            getSharedPreferences("pocketpad", Context.MODE_PRIVATE)
                .edit().putBoolean("use_udp", useUdp).apply()
            if (wsClient.isConnected || udpClient.isConnected) {
                wsClient.stop()
                udpClient.stop()
                connected = false
                val host = ipInput.text.toString().trim().removePrefix("http://").substringBefore("/")
                if (host.isNotEmpty()) {
                    if (useUdp) udpClient.start(host, 5050) else wsClient.start(host, 80)
                }
            } else {
                pillWs.text = if (useUdp) "UDP: Idle" else "WS: Idle"
            }
        }
        val btnWifi = makeSmallButton("Wi-Fi", "#1E293B") { showWifiSetupDialog() }
        val btnParams = {
            LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { marginEnd = d(6) }
        }
        btnWifi.layoutParams = btnParams()
        btnProto.layoutParams = btnParams()
        btnMode = makeSmallButton("PS3 DS3", "#1E293B") { toggleMode() }
        header.addView(title)
        header.addView(btnWifi)
        header.addView(btnProto)
        header.addView(btnMode)
        col.addView(header)

        // Connection card
        val connCard = makeCard(d(12))
        val connRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        ipInput = EditText(this).apply {
            hint = "Cardputer IP (e.g. 192.168.1.142)"
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            setTextColor(Color.WHITE)
            setHintTextColor(Color.parseColor("#64748B"))
            setPadding(d(12), d(10), d(12), d(10))
            background = roundBg("#0B1020", "#334155", d(8))
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = d(8)
            }
        }
        btnConnect = makeSmallButton("Connect", "#2563EB") {
            ipInput.clearFocus()
            if (wsClient.isConnected || udpClient.isConnected || btnConnect.text == "Disconnect") {
                wsClient.stop()
                udpClient.stop()
                connected = false
                rttMs = -1L
                window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                btnConnect.text = "Connect"
                pillWs.text = if (useUdp) "UDP: Disconnected" else "WS: Disconnected"
                stylePill(pillWs, ok = false)
            } else {
                val host = ipInput.text.toString().trim().removePrefix("http://").substringBefore("/")
                if (host.isNotEmpty()) {
                    getSharedPreferences("pocketpad", Context.MODE_PRIVATE)
                        .edit().putString("host", host).apply()
                    rttMs = -1L
                    pillWs.text = if (useUdp) "UDP: Connecting..." else "WS: Connecting..."
                    stylePill(pillWs, ok = false)
                    btnConnect.text = "Disconnect"
                    if (useUdp) {
                        udpClient.start(host, 5050)
                    } else {
                        wsClient.start(host, 80)
                    }
                }
            }
        }
        connRow.addView(ipInput)
        connRow.addView(btnConnect)
        connCard.addView(connRow)

        // Status pills row
        val pills = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, d(10), 0, 0)
        }
        pillWs = makePill(if (useUdp) "UDP: Idle" else "WS: Idle", d(6))
        pillUsb = makePill("USB: --", d(6))
        pillHz = makePill("0 Hz", d(6))
        pills.addView(pillWs)
        pills.addView(pillUsb)
        pills.addView(pillHz)

        ledViews = Array(4) { i ->
            TextView(this).apply {
                text = "P${i + 1}"
                textSize = 11f
                setTypeface(null, Typeface.BOLD)
                gravity = Gravity.CENTER
                setTextColor(Color.parseColor("#64748B"))
                background = roundBg("#1E293B", "#334155", d(4))
                layoutParams = LinearLayout.LayoutParams(d(26), d(22)).apply {
                    marginEnd = d(4)
                }
            }.also { pills.addView(it) }
        }
        connCard.addView(pills)
        col.addView(connCard)

        // Controller + Gyro card
        val padCard = makeCard(d(12))
        txtPadName = TextView(this).apply {
            text = "Pair or plug in DualSense / DS4 / Xbox controller"
            textSize = 14f
            setTypeface(null, Typeface.BOLD)
            setTextColor(Color.parseColor("#CBD5E1"))
        }
        txtSticks = TextView(this).apply {
            text = "L:128,128  R:128,128  L2:0 R2:0"
            textSize = 12f
            typeface = Typeface.MONOSPACE
            setTextColor(Color.parseColor("#94A3B8"))
            setPadding(0, d(6), 0, d(6))
        }
        val gyroRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        txtImu = TextView(this).apply {
            text = "Sixaxis IMU: Waiting..."
            textSize = 11f
            typeface = Typeface.MONOSPACE
            setTextColor(Color.parseColor("#94A3B8"))
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
        }
        btnGyro = makeSmallButton("Gyro: Controller", "#1E293B") {
            gyroSource = when (gyroSource) {
                GyroSource.CONTROLLER -> GyroSource.PHONE
                GyroSource.PHONE -> GyroSource.OFF
                GyroSource.OFF -> GyroSource.CONTROLLER
            }
            btnGyro.text = when (gyroSource) {
                GyroSource.CONTROLLER -> "Gyro: Controller"
                GyroSource.PHONE -> "Gyro: Phone"
                GyroSource.OFF -> "Gyro: Off"
            }
            bindSensors()
        }
        gyroRow.addView(txtImu)
        gyroRow.addView(btnGyro)

        padCard.addView(txtPadName)
        padCard.addView(txtSticks)
        padCard.addView(gyroRow)
        col.addView(padCard)

        // On-screen system buttons card (PS/Guide, Select, Start)
        val sysCard = makeCard(d(12))
        val sysLabel = TextView(this).apply {
            text = "On-Screen System Buttons (hold PS for shutdown menu)"
            textSize = 11f
            setTextColor(Color.parseColor("#64748B"))
            setPadding(0, 0, 0, d(8))
        }
        val sysRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
        }
        sysRow.addView(makeTouchPadButton("SELECT", StickMapper.BTN_SELECT, "#1E293B", "#334155"))
        sysRow.addView(makeTouchPadButton("PS / GUIDE", StickMapper.BTN_PS, "#7F1D1D", "#EF4444"))
        sysRow.addView(makeTouchPadButton("START", StickMapper.BTN_START, "#1E293B", "#334155"))
        sysCard.addView(sysLabel)
        sysCard.addView(sysRow)
        col.addView(sysCard)

        setContentView(root)
    }

    private fun makeCard(pad: Int): LinearLayout {
        val dp = resources.displayMetrics.density
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(pad, pad, pad, pad)
            background = roundBg("#11182C", "#1E293B", (12 * dp).toInt())
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = (10 * dp).toInt() }
        }
    }

    private fun roundBg(fillHex: String, strokeHex: String, radiusPx: Int): GradientDrawable {
        return GradientDrawable().apply {
            setColor(Color.parseColor(fillHex))
            setStroke(2, Color.parseColor(strokeHex))
            cornerRadius = radiusPx.toFloat()
        }
    }

    private fun makeSmallButton(label: String, bgHex: String, onClick: () -> Unit): Button {
        val dp = resources.displayMetrics.density
        return Button(this).apply {
            text = label
            isAllCaps = false
            textSize = 12f
            setTextColor(Color.WHITE)
            background = roundBg(bgHex, "#334155", (8 * dp).toInt())
            setPadding((12 * dp).toInt(), (8 * dp).toInt(), (12 * dp).toInt(), (8 * dp).toInt())
            minHeight = 0
            minimumHeight = 0
            isFocusable = false
            setOnClickListener { onClick() }
        }
    }

    private fun makePill(label: String, marginEndPx: Int): TextView {
        val dp = resources.displayMetrics.density
        return TextView(this).apply {
            text = label
            textSize = 11f
            setTextColor(Color.parseColor("#CBD5E1"))
            background = roundBg("#131B31", "#243252", (6 * dp).toInt())
            setPadding((8 * dp).toInt(), (4 * dp).toInt(), (8 * dp).toInt(), (4 * dp).toInt())
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { marginEnd = marginEndPx }
        }
    }

    private fun stylePill(tv: TextView, ok: Boolean) {
        val dp = resources.displayMetrics.density
        tv.setTextColor(Color.parseColor(if (ok) "#4ADE80" else "#F87171"))
        tv.background = roundBg("#131B31", if (ok) "#22C55E" else "#EF4444", (6 * dp).toInt())
    }

    private fun makeTouchPadButton(label: String, bit: Int, fill: String, stroke: String): TextView {
        val dp = resources.displayMetrics.density
        return TextView(this).apply {
            text = label
            textSize = 14f
            setTypeface(null, Typeface.BOLD)
            gravity = Gravity.CENTER
            setTextColor(Color.WHITE)
            background = roundBg(fill, stroke, (10 * dp).toInt())
            setPadding((8 * dp).toInt(), (18 * dp).toInt(), (8 * dp).toInt(), (18 * dp).toInt())
            layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginStart = (4 * dp).toInt()
                marginEnd = (4 * dp).toInt()
            }
            setOnTouchListener { v, ev ->
                when (ev.actionMasked) {
                    MotionEvent.ACTION_DOWN -> {
                        synchronized(stateLock) { touchButtons = touchButtons or bit }
                        v.alpha = 0.65f
                    }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                        synchronized(stateLock) { touchButtons = touchButtons and bit.inv() }
                        v.alpha = 1.0f
                    }
                }
                true
            }
        }
    }

    private fun updateLedsUi(leds: Int) {
        val dp = resources.displayMetrics.density
        for (i in 0 until 4) {
            val on = (leds and (1 shl i)) != 0
            ledViews[i].setTextColor(if (on) Color.WHITE else Color.parseColor("#64748B"))
            ledViews[i].background = roundBg(if (on) "#DC2626" else "#1E293B", "#334155", (4 * dp).toInt())
        }
    }

    private fun refreshModeAsync() {
        val host = ipInput.text.toString().trim()
        if (host.isEmpty()) return
        bgExec.execute {
            val m = WsClient.fetchMode(host) ?: return@execute
            curMode = m
            uiHandler.post {
                btnMode.text = if (curMode == "x360") "Xbox 360" else "PS3 DS3"
            }
        }
    }

    private fun toggleMode() {
        val host = ipInput.text.toString().trim()
        if (host.isEmpty()) return
        val next = if (curMode == "x360") "ps3" else "x360"
        btnMode.text = "Rebooting..."
        bgExec.execute {
            WsClient.postMode(host, next)
            curMode = next
            uiHandler.postDelayed({
                btnMode.text = if (curMode == "x360") "Xbox 360" else "PS3 DS3"
            }, 2500)
        }
    }

    private fun refreshGamepad() {
        var found: InputDevice? = null
        for (id in inputManager.inputDeviceIds) {
            val dev = inputManager.getInputDevice(id) ?: continue
            val src = dev.sources
            val isPad = ((src and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD) ||
                ((src and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK)
            if (isPad && !dev.isVirtual) {
                found = dev
                break
            }
        }
        activeGamepad = found
        txtPadName.text = found?.let {
            "Controller: ${it.name} (${String.format("%04X:%04X", it.vendorId, it.productId)})"
        } ?: "No gamepad detected — pair DualSense / DS4 / Xbox"
        bindSensors()
    }

    private fun unregisterSensors() {
        activeSensorManager?.unregisterListener(this)
        activeSensorManager = null
        imuActive = false
        imuAx = StickMapper.IMU_NEUTRAL
        imuAy = StickMapper.IMU_NEUTRAL
        imuAz = StickMapper.IMU_Z_FLAT
        imuGz = StickMapper.IMU_NEUTRAL
    }

    private fun bindSensors() {
        unregisterSensors()
        if (gyroSource == GyroSource.OFF) {
            txtImu.text = "Sixaxis IMU: Off"
            return
        }

        var sm: SensorManager? = null
        var label = ""
        if (gyroSource == GyroSource.CONTROLLER && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val pad = activeGamepad
            if (pad != null) {
                val padSm = pad.sensorManager
                if (padSm.getDefaultSensor(Sensor.TYPE_ACCELEROMETER) != null ||
                    padSm.getDefaultSensor(Sensor.TYPE_GYROSCOPE) != null
                ) {
                    sm = padSm
                    label = "Controller IMU"
                } else {
                    // Some Android kernels expose DualSense/DS4 Motion Sensors as a separate InputDevice
                    for (id in inputManager.inputDeviceIds) {
                        val d = inputManager.getInputDevice(id) ?: continue
                        if (d.isVirtual) continue
                        if (d.vendorId == pad.vendorId && d.productId == pad.productId) {
                            val dSm = d.sensorManager
                            if (dSm.getDefaultSensor(Sensor.TYPE_ACCELEROMETER) != null ||
                                dSm.getDefaultSensor(Sensor.TYPE_GYROSCOPE) != null
                            ) {
                                sm = dSm
                                label = "Controller IMU"
                                break
                            }
                        }
                    }
                }
            }
        }
        if (sm == null && gyroSource == GyroSource.PHONE) {
            sm = phoneSensorManager
            label = "Phone IMU"
        }
        if (sm == null) {
            txtImu.text = if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
                "Controller IMU needs Android 12+ (tap Gyro for Phone)"
            } else {
                "No IMU on controller (tap Gyro for Phone)"
            }
            return
        }

        val acc = sm.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
        val gyr = sm.getDefaultSensor(Sensor.TYPE_GYROSCOPE)
        val delay = SensorManager.SENSOR_DELAY_GAME
        if (acc != null) sm.registerListener(this, acc, delay)
        if (gyr != null) sm.registerListener(this, gyr, delay)
        activeSensorManager = sm
        txtImu.text = "Sixaxis IMU: $label active"
    }

    override fun onSensorChanged(event: SensorEvent) {
        when (event.sensor.type) {
            Sensor.TYPE_ACCELEROMETER -> {
                // Genuine DS3 wire frame (0g=512, 1g=113):
                //   X: +1g left-grip down, -1g right-grip down
                //   Y: -1g front/triggers down, +1g back down (pitch)
                //   Z: -1g flat face-up (399), +1g upside down (625)
                val gx = event.values[0] / 9.80665
                val gy = event.values[1] / 9.80665
                val gz = event.values[2] / 9.80665
                if (gyroSource == GyroSource.PHONE) {
                    // Android Phone SensorManager: +X right, +Y forward/top, +Z up (+1g when flat)
                    imuAx = StickMapper.clamp10(512.0 + gx * 113.0)
                    imuAy = StickMapper.clamp10(512.0 + gy * 113.0)
                    imuAz = StickMapper.clamp10(512.0 - gz * 113.0)
                } else {
                    // DualSense/DS4 via Android hid-playstation (.kl): +X right, +Y up (+1g when flat), +Z toward player
                    imuAx = StickMapper.clamp10(512.0 + gx * 113.0)
                    imuAy = StickMapper.clamp10(512.0 - gz * 113.0)
                    imuAz = StickMapper.clamp10(512.0 - gy * 113.0)
                }
                imuActive = true
            }
            Sensor.TYPE_GYROSCOPE -> {
                // Android rad/s; DualSense yaw is Y axis on controller, Z axis on phone held flat
                val yawRad = if (gyroSource == GyroSource.PHONE) event.values[2] else event.values[1]
                val yawDps = Math.toDegrees(yawRad.toDouble())
                imuGz = StickMapper.clamp10(512.0 + yawDps * (123.0 / 90.0))
                imuActive = true
            }
        }
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}

    @Synchronized
    private fun applyRumble(large: Int, small: Int, forceRefresh: Boolean = false) {
        val now = SystemClock.elapsedRealtime()
        if (!forceRefresh && large == lastRumbleLargeSent && small == lastRumbleSmallSent) {
            if ((large == 0 && small == 0) || (now - lastRumbleRefreshMs) < 600L) return
        }
        lastRumbleLargeSent = large
        lastRumbleSmallSent = small
        lastRumbleRefreshMs = now
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return
        val pad = activeGamepad ?: return
        try {
            val vm = pad.vibratorManager
            if (large <= 0 && small <= 0) {
                vm.cancel()
                return
            }
            val ids = vm.vibratorIds
            if (ids.size >= 2) {
                val builder = CombinedVibration.startParallel()
                if (large > 0) {
                    builder.addVibrator(ids[0], VibrationEffect.createOneShot(1000L, large.coerceIn(1, 255)))
                }
                if (small > 0) {
                    builder.addVibrator(ids[1], VibrationEffect.createOneShot(1000L, small.coerceIn(1, 255)))
                }
                vm.vibrate(builder.combine())
            } else {
                val amp = maxOf(large, small).coerceIn(1, 255)
                val effect = VibrationEffect.createOneShot(1000L, amp)
                vm.vibrate(CombinedVibration.createParallel(effect))
            }
        } catch (_: Exception) {
        }
    }

    private fun isGamepadSource(source: Int): Boolean {
        return (source and InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
            (source and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK ||
            (source and InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (!isGamepadSource(event.source)) {
            return super.dispatchKeyEvent(event)
        }
        val bit = when (event.keyCode) {
            KeyEvent.KEYCODE_BUTTON_SELECT -> StickMapper.BTN_SELECT
            KeyEvent.KEYCODE_BUTTON_THUMBL -> StickMapper.BTN_L3
            KeyEvent.KEYCODE_BUTTON_THUMBR -> StickMapper.BTN_R3
            KeyEvent.KEYCODE_BUTTON_START  -> StickMapper.BTN_START
            KeyEvent.KEYCODE_DPAD_UP       -> StickMapper.BTN_UP
            KeyEvent.KEYCODE_DPAD_RIGHT    -> StickMapper.BTN_RIGHT
            KeyEvent.KEYCODE_DPAD_DOWN     -> StickMapper.BTN_DOWN
            KeyEvent.KEYCODE_DPAD_LEFT     -> StickMapper.BTN_LEFT
            KeyEvent.KEYCODE_BUTTON_L2     -> StickMapper.BTN_L2
            KeyEvent.KEYCODE_BUTTON_R2     -> StickMapper.BTN_R2
            KeyEvent.KEYCODE_BUTTON_L1     -> StickMapper.BTN_L1
            KeyEvent.KEYCODE_BUTTON_R1     -> StickMapper.BTN_R1
            KeyEvent.KEYCODE_BUTTON_Y      -> StickMapper.BTN_TRIANGLE
            KeyEvent.KEYCODE_BUTTON_B      -> StickMapper.BTN_CIRCLE
            KeyEvent.KEYCODE_BUTTON_A      -> StickMapper.BTN_CROSS
            KeyEvent.KEYCODE_BUTTON_X      -> StickMapper.BTN_SQUARE
            KeyEvent.KEYCODE_BUTTON_MODE   -> StickMapper.BTN_PS
            else -> 0
        }
        if (bit == 0) return super.dispatchKeyEvent(event)
        synchronized(stateLock) {
            if (event.action == KeyEvent.ACTION_DOWN) {
                gpButtons = gpButtons or bit
            } else if (event.action == KeyEvent.ACTION_UP) {
                gpButtons = gpButtons and bit.inv()
            }
        }
        return true
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        if ((event.source and InputDevice.SOURCE_JOYSTICK) != InputDevice.SOURCE_JOYSTICK) {
            return super.dispatchGenericMotionEvent(event)
        }
        val lx = event.getAxisValue(MotionEvent.AXIS_X)
        val ly = event.getAxisValue(MotionEvent.AXIS_Y)
        val dev = event.device
        val hasZ = dev?.getMotionRange(MotionEvent.AXIS_Z, event.source) != null
        val hasRz = dev?.getMotionRange(MotionEvent.AXIS_RZ, event.source) != null
        val rx = if (hasZ) event.getAxisValue(MotionEvent.AXIS_Z) else event.getAxisValue(MotionEvent.AXIS_RX)
        val ry = if (hasRz) event.getAxisValue(MotionEvent.AXIS_RZ) else event.getAxisValue(MotionEvent.AXIS_RY)

        val l2 = maxOf(
            event.getAxisValue(MotionEvent.AXIS_LTRIGGER),
            event.getAxisValue(MotionEvent.AXIS_BRAKE)
        ).coerceIn(0f, 1f)
        val r2 = maxOf(
            event.getAxisValue(MotionEvent.AXIS_RTRIGGER),
            event.getAxisValue(MotionEvent.AXIS_GAS)
        ).coerceIn(0f, 1f)

        val hx = event.getAxisValue(MotionEvent.AXIS_HAT_X)
        val hy = event.getAxisValue(MotionEvent.AXIS_HAT_Y)
        var hb = 0
        if (hx < -0.5f) hb = hb or StickMapper.BTN_LEFT
        if (hx > 0.5f) hb = hb or StickMapper.BTN_RIGHT
        if (hy < -0.5f) hb = hb or StickMapper.BTN_UP
        if (hy > 0.5f) hb = hb or StickMapper.BTN_DOWN

        synchronized(stateLock) {
            rawLx = lx; rawLy = ly; rawRx = rx; rawRy = ry
            rawL2 = l2; rawR2 = r2
            hatButtons = hb
        }
        return true
    }

    private fun startLoops() {
        stopLoops()
        val curBuf = ByteArray(18)
        val udpBuf = ByteArray(20)
        val lastBuf = ByteArray(18)
        val pingBuf = ByteArray(5)
        var udpSeq = 0
        var lastSentMs = 0L
        var lastPingMs = 0L
        var hzWindowMs = SystemClock.elapsedRealtime()

        txExec = Executors.newSingleThreadScheduledExecutor().also { exec ->
            exec.scheduleAtFixedRate({
                try {
                    val now = SystemClock.elapsedRealtime()
                    var mask: Int
                    val lx: Int; val ly: Int; val rx: Int; val ry: Int
                    var l2: Int; var r2: Int
                    synchronized(stateLock) {
                        mask = gpButtons or touchButtons or hatButtons
                        val l = StickMapper.mapStick(rawLx, rawLy)
                        val r = StickMapper.mapStick(rawRx, rawRy)
                        lx = l.first; ly = l.second
                        rx = r.first; ry = r.second
                        l2 = StickMapper.clamp255(rawL2 * 255.0)
                        r2 = StickMapper.clamp255(rawR2 * 255.0)
                    }
                    if (l2 > 5) mask = mask or StickMapper.BTN_L2
                    else if ((mask and StickMapper.BTN_L2) != 0) l2 = 255
                    if (r2 > 5) mask = mask or StickMapper.BTN_R2
                    else if ((mask and StickMapper.BTN_R2) != 0) r2 = 255

                    lastLx = lx; lastLy = ly; lastRx = rx; lastRy = ry; lastL2 = l2; lastR2 = r2

                    val activeUdp = useUdp && udpClient.isConnected
                    val activeWs = !useUdp && wsClient.isConnected
                    if (activeUdp || activeWs) {
                        StickMapper.packFrame(curBuf, mask, lx, ly, rx, ry, l2, r2, imuAx, imuAy, imuAz, imuGz)
                        var changed = false
                        for (i in 1 until 10) {
                            if (curBuf[i] != lastBuf[i]) { changed = true; break }
                        }
                        if (!changed && imuActive) {
                            val oAx = (lastBuf[10].toInt() and 0xFF) or ((lastBuf[11].toInt() and 0x03) shl 8)
                            val oAy = (lastBuf[12].toInt() and 0xFF) or ((lastBuf[13].toInt() and 0x03) shl 8)
                            val oAz = (lastBuf[14].toInt() and 0xFF) or ((lastBuf[15].toInt() and 0x03) shl 8)
                            val oGz = (lastBuf[16].toInt() and 0xFF) or ((lastBuf[17].toInt() and 0x03) shl 8)
                            if (abs(imuAx - oAx) >= 2 || abs(imuAy - oAy) >= 2 || abs(imuAz - oAz) >= 2 || abs(imuGz - oGz) >= 2) {
                                changed = true
                            }
                        }
                        if (changed || (now - lastSentMs) >= 40L) {
                            val sent = if (activeUdp) {
                                StickMapper.packUdpFrame(udpBuf, udpSeq, mask, lx, ly, rx, ry, l2, r2, imuAx, imuAy, imuAz, imuGz)
                                udpClient.sendBinary(udpBuf)
                            } else {
                                wsClient.sendBinary(curBuf)
                            }
                            if (sent) {
                                if (activeUdp) udpSeq = (udpSeq + 1) and 0xFFFF
                                System.arraycopy(curBuf, 0, lastBuf, 0, 18)
                                lastSentMs = now
                                txCount++
                            }
                        }
                        if ((now - lastPingMs) >= 1000L) {
                            pingSentMs = now
                            lastPingMs = now
                            if (activeUdp) {
                                val tok = pingToken + 1
                                pingToken = tok
                                pingBuf[0] = 0x50
                                pingBuf[1] = (tok and 0xFF).toByte()
                                pingBuf[2] = ((tok ushr 8) and 0xFF).toByte()
                                pingBuf[3] = ((tok ushr 16) and 0xFF).toByte()
                                pingBuf[4] = ((tok ushr 24) and 0xFF).toByte()
                                udpClient.sendBinary(pingBuf)
                            } else {
                                wsClient.sendBinary(byteArrayOf(0x50))
                            }
                        }
                        if (curRumbleLarge > 0 || curRumbleSmall > 0) {
                            applyRumble(curRumbleLarge, curRumbleSmall)
                        }
                    }

                    if ((now - hzWindowMs) >= 1000L) {
                        lastHz = txCount
                        txCount = 0
                        hzWindowMs = now
                    }
                } catch (_: Exception) {
                }
            }, 0L, 4L, TimeUnit.MILLISECONDS)
        }

        // 15 Hz UI refresh
        val uiTick = object : Runnable {
            override fun run() {
                txtSticks.text = "L:$lastLx,$lastLy  R:$lastRx,$lastRy  L2:$lastL2 R2:$lastR2"
                if (imuActive) {
                    txtImu.text = "Sixaxis X:$imuAx Y:$imuAy Z:$imuAz G:$imuGz"
                }
                if (connected) {
                    val proto = if (useUdp) "UDP" else "WS"
                    if (rttMs >= 0) pillWs.text = "$proto: ${rttMs} ms"
                    pillUsb.text = if (usbOk) "USB: OK" else "USB: NO"
                    stylePill(pillUsb, ok = usbOk)
                    pillHz.text = "$lastHz Hz"
                    updateLedsUi(playerLeds)
                }
                uiHandler.postDelayed(this, 66L)
            }
        }
        uiHandler.post(uiTick)
    }

    private fun showWifiSetupDialog() {
        val dp = resources.displayMetrics.density
        fun d(v: Int) = (v * dp).toInt()

        val curHost = ipInput.text.toString().trim().removePrefix("http://").substringBefore("/")
        var useSetupAp = !connected

        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(d(16), d(14), d(16), d(10))
            setBackgroundColor(Color.parseColor("#0F172A"))
        }

        val hintView = TextView(this).apply {
            text = "1. Hold Fn+W on Cardputer-ADV and join Wi-Fi 'Cardputer-SixAxis-Setup'.\n2. Tap Scan 2.4 GHz, pick your router, and Save & Connect."
            textSize = 12f
            setTextColor(Color.parseColor("#94A3B8"))
            setPadding(0, 0, 0, d(10))
        }
        box.addView(hintView)

        val topRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        lateinit var btnTarget: Button
        btnTarget = makeSmallButton(
            if (useSetupAp || curHost.isEmpty()) "Target: AP (192.168.4.1)" else "Target: $curHost",
            "#1E293B"
        ) {
            if (curHost.isNotEmpty() && curHost != "192.168.4.1") {
                useSetupAp = !useSetupAp
                btnTarget.text = if (useSetupAp) "Target: AP (192.168.4.1)" else "Target: $curHost"
            }
        }
        btnTarget.layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f).apply {
            marginEnd = d(8)
        }

        val listWrap = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, d(8), 0, d(8))
        }
        val listScroll = ScrollView(this).apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, d(150)).apply {
                topMargin = d(8)
                bottomMargin = d(8)
            }
            background = roundBg("#0B1020", "#1E293B", d(8))
            addView(listWrap)
        }

        val ssidInput = EditText(this).apply {
            hint = "2.4 GHz Wi-Fi SSID"
            setTextColor(Color.WHITE)
            setHintTextColor(Color.parseColor("#64748B"))
            setPadding(d(12), d(10), d(12), d(10))
            background = roundBg("#0B1020", "#334155", d(8))
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { bottomMargin = d(8) }
        }
        val passInput = EditText(this).apply {
            hint = "Wi-Fi Password (blank if Open)"
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            setTextColor(Color.WHITE)
            setHintTextColor(Color.parseColor("#64748B"))
            setPadding(d(12), d(10), d(12), d(10))
            background = roundBg("#0B1020", "#334155", d(8))
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { bottomMargin = d(8) }
        }
        val statusText = TextView(this).apply {
            text = "Tap Scan 2.4 GHz to list nearby networks."
            textSize = 12f
            setTextColor(Color.parseColor("#94A3B8"))
        }

        val btnScan = makeSmallButton("Scan 2.4 GHz", "#0F766E") {
            val target = if (useSetupAp || curHost.isEmpty()) "192.168.4.1" else curHost
            statusText.text = "Scanning 2.4 GHz networks via $target..."
            listWrap.removeAllViews()
            bgExec.execute {
                val nets = WsClient.scanWifi(target)
                uiHandler.post {
                    if (nets == null) {
                        statusText.text = "Scan failed. Join 'Cardputer-SixAxis-Setup' Wi-Fi first."
                        return@post
                    }
                    if (nets.isEmpty()) {
                        statusText.text = "No 2.4 GHz networks found."
                        return@post
                    }
                    statusText.text = "Found ${nets.size} network(s). Tap one to select:"
                    for (n in nets) {
                        val row = TextView(this).apply {
                            text = "${n.ssid}   (${n.rssi} dBm • ${n.auth})"
                            textSize = 13f
                            setTextColor(Color.parseColor("#E2E8F0"))
                            setPadding(d(12), d(10), d(12), d(10))
                            setOnClickListener {
                                ssidInput.setText(n.ssid)
                                if (n.open) passInput.setText("") else passInput.requestFocus()
                                statusText.text = "Selected '${n.ssid}'. Enter password and tap Save & Connect."
                            }
                        }
                        listWrap.addView(row)
                    }
                }
            }
        }
        topRow.addView(btnTarget)
        topRow.addView(btnScan)

        val btnSave = makeSmallButton("Save & Connect", "#2563EB") {
            val ssid = ssidInput.text.toString().trim()
            if (ssid.isEmpty()) {
                statusText.text = "Enter or tap a Wi-Fi SSID first."
                return@makeSmallButton
            }
            val pass = passInput.text.toString()
            val target = if (useSetupAp || curHost.isEmpty()) "192.168.4.1" else curHost
            statusText.text = "Sending credentials for '$ssid' to $target..."
            bgExec.execute {
                val ok = WsClient.connectWifi(target, ssid, pass)
                uiHandler.post {
                    statusText.text = if (ok) {
                        "Saved! Cardputer-ADV is joining '$ssid'. Reconnect your phone to your router Wi-Fi and enter the IP shown on the Cardputer screen."
                    } else {
                        "Failed to send credentials to $target."
                    }
                }
            }
        }
        btnSave.layoutParams = LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT,
            LinearLayout.LayoutParams.WRAP_CONTENT
        ).apply { topMargin = d(8) }

        box.addView(topRow)
        box.addView(listScroll)
        box.addView(ssidInput)
        box.addView(passInput)
        box.addView(statusText)
        box.addView(btnSave)

        AlertDialog.Builder(this)
            .setTitle("First-Time Wi-Fi Setup")
            .setView(box)
            .setNegativeButton("Close", null)
            .show()
    }

    private fun stopLoops() {
        uiHandler.removeCallbacksAndMessages(null)
        txExec?.shutdownNow()
        txExec = null
    }
}
