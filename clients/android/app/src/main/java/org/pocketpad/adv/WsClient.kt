package org.pocketpad.adv

import android.util.Base64
import java.io.BufferedInputStream
import java.io.IOException
import java.io.OutputStream
import java.net.HttpURLConnection
import java.net.InetSocketAddress
import java.net.Socket
import java.net.URL
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.concurrent.atomic.AtomicBoolean
import org.json.JSONArray
import org.json.JSONObject

data class WifiNetwork(
    val ssid: String,
    val rssi: Int,
    val auth: String,
    val open: Boolean
)

data class DeviceStatus(
    val mode: String,
    val batt: Int,
    val charging: Boolean,
    val ssid: String
)

/**
 * Lightweight RFC 6455 binary WebSocket client over raw TCP_NODELAY socket.
 * Zero external dependencies, plain ws:// LAN for minimum latency.
 */
class WsClient(
    private val onConnected: () -> Unit,
    private val onDisconnected: (String) -> Unit,
    private val onStatusFrame: (usbOk: Boolean, leds: Int, rumbleLarge: Int, rumbleSmall: Int) -> Unit
) {
    private val rng = SecureRandom()
    private val writeLock = Any()
    private val running = AtomicBoolean(false)

    @Volatile private var socket: Socket? = null
    @Volatile private var outStream: OutputStream? = null
    private var worker: Thread? = null

    val isConnected: Boolean
        get() = socket?.let { it.isConnected && !it.isClosed } == true

    fun start(host: String, port: Int = 80) {
        stop()
        running.set(true)
        worker = Thread({
            while (running.get()) {
                try {
                    connectAndRead(host, port)
                } catch (e: Exception) {
                    closeSocket()
                    if (running.get()) {
                        onDisconnected(e.message ?: "disconnected")
                        try { Thread.sleep(1000) } catch (_: InterruptedException) { break }
                    }
                }
            }
        }, "PocketPad-WS").apply {
            isDaemon = true
            start()
        }
    }

    fun stop() {
        running.set(false)
        closeSocket()
        worker?.interrupt()
        worker = null
    }

    private fun closeSocket() {
        synchronized(writeLock) {
            try { socket?.close() } catch (_: Exception) {}
            socket = null
            outStream = null
        }
    }

    private fun connectAndRead(host: String, port: Int) {
        val s = Socket()
        s.tcpNoDelay = true
        s.connect(InetSocketAddress(host, port), 3000)
        s.soTimeout = 0

        val keyBytes = ByteArray(16).also { rng.nextBytes(it) }
        val key = Base64.encodeToString(keyBytes, Base64.NO_WRAP)

        val out = s.getOutputStream()
        val req = buildString {
            append("GET /ws HTTP/1.1\r\n")
            append("Host: ").append(host).append(':').append(port).append("\r\n")
            append("Upgrade: websocket\r\n")
            append("Connection: Upgrade\r\n")
            append("Sec-WebSocket-Key: ").append(key).append("\r\n")
            append("Sec-WebSocket-Version: 13\r\n\r\n")
        }
        out.write(req.toByteArray(Charsets.US_ASCII))
        out.flush()

        val inp = BufferedInputStream(s.getInputStream(), 1024)
        val headerBuf = StringBuilder()
        var state = 0
        while (state < 4) {
            val b = inp.read()
            if (b < 0) throw IOException("Handshake EOF")
            headerBuf.append(b.toChar())
            state = when {
                state == 0 && b == '\r'.code -> 1
                state == 1 && b == '\n'.code -> 2
                state == 2 && b == '\r'.code -> 3
                state == 3 && b == '\n'.code -> 4
                b == '\r'.code -> 1
                else -> 0
            }
            if (headerBuf.length > 4096) throw IOException("Handshake too large")
        }

        val hdr = headerBuf.toString()
        val firstLine = hdr.substringBefore("\r\n")
        if (!firstLine.contains("101")) {
            s.close()
            throw IOException("WS upgrade failed: $firstLine")
        }

        val acceptHash = MessageDigest.getInstance("SHA-1")
            .digest((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").toByteArray(Charsets.US_ASCII))
        val expectedAccept = Base64.encodeToString(acceptHash, Base64.NO_WRAP)
        if (!hdr.contains(expectedAccept)) {
            s.close()
            throw IOException("Invalid Sec-WebSocket-Accept")
        }

        synchronized(writeLock) {
            socket = s
            outStream = out
        }
        onConnected()

        // Read incoming WS frames
        while (running.get()) {
            val b0 = inp.read()
            if (b0 < 0) throw IOException("Connection closed")
            val b1 = inp.read()
            if (b1 < 0) throw IOException("Connection closed")

            val opcode = b0 and 0x0F
            val masked = (b1 and 0x80) != 0
            var len = (b1 and 0x7F).toLong()
            if (len == 126L) {
                val h = inp.read()
                val l = inp.read()
                if (h < 0 || l < 0) throw IOException("EOF")
                len = ((h shl 8) or l).toLong()
            } else if (len == 127L) {
                len = 0
                for (i in 0 until 8) {
                    val v = inp.read()
                    if (v < 0) throw IOException("EOF")
                    len = (len shl 8) or v.toLong()
                }
            }
            val mask = if (masked) ByteArray(4).also { readFully(inp, it) } else null
            if (len > 4096) throw IOException("Frame too large")
            val payload = ByteArray(len.toInt())
            readFully(inp, payload)
            if (mask != null) {
                for (i in payload.indices) {
                    payload[i] = (payload[i].toInt() xor mask[i and 3].toInt()).toByte()
                }
            }

            when (opcode) {
                0x8 -> throw IOException("Server closed WS")
                0x9 -> sendFrame(0x8A, payload) // Pong
                0x2 -> {
                    if (payload.size >= 4 && payload[0].toInt() == 0x44) {
                        val usbOk = (payload[1].toInt() and 1) != 0
                        val leds = payload[2].toInt() and 0x0F
                        val rumbleLarge = payload[3].toInt() and 0xFF
                        val rumbleSmall = if (payload.size >= 5) payload[4].toInt() and 0xFF else 0
                        onStatusFrame(usbOk, leds, rumbleLarge, rumbleSmall)
                    }
                }
            }
        }
    }

    private fun readFully(inp: BufferedInputStream, dst: ByteArray) {
        var off = 0
        while (off < dst.size) {
            val n = inp.read(dst, off, dst.size - off)
            if (n < 0) throw IOException("Unexpected EOF")
            off += n
        }
    }

    fun sendBinary(payload: ByteArray): Boolean = sendFrame(0x82, payload)

    private fun sendFrame(firstByte: Int, payload: ByteArray): Boolean {
        val out = outStream ?: return false
        val n = payload.size
        val mask = ByteArray(4).also { rng.nextBytes(it) }
        val hdrLen = if (n < 126) 6 else 8
        val frame = ByteArray(hdrLen + n)
        frame[0] = firstByte.toByte()
        var pos = 2
        if (n < 126) {
            frame[1] = (0x80 or n).toByte()
        } else {
            frame[1] = (0x80 or 126).toByte()
            frame[2] = ((n ushr 8) and 0xFF).toByte()
            frame[3] = (n and 0xFF).toByte()
            pos = 4
        }
        System.arraycopy(mask, 0, frame, pos, 4)
        pos += 4
        for (i in 0 until n) {
            frame[pos + i] = (payload[i].toInt() xor mask[i and 3].toInt()).toByte()
        }
        return try {
            synchronized(writeLock) {
                val cur = outStream ?: return false
                cur.write(frame)
                cur.flush()
            }
            true
        } catch (_: IOException) {
            closeSocket()
            false
        }
    }

    companion object {
        fun fetchMode(host: String, port: Int = 80): String? {
            return fetchStatus(host, port)?.mode
        }

        fun fetchStatus(host: String, port: Int = 80): DeviceStatus? {
            return try {
                val conn = URL("http://$host:$port/api/status").openConnection() as HttpURLConnection
                conn.connectTimeout = 2000
                conn.readTimeout = 2000
                val text = conn.inputStream.bufferedReader().readText()
                conn.disconnect()
                val obj = JSONObject(text)
                DeviceStatus(
                    mode = obj.optString("mode", "ps3"),
                    batt = obj.optInt("batt", -1),
                    charging = obj.optBoolean("charging", false),
                    ssid = obj.optString("ssid", "")
                )
            } catch (_: Exception) {
                null
            }
        }

        fun scanWifi(host: String, port: Int = 80): List<WifiNetwork>? {
            return try {
                val conn = URL("http://$host:$port/api/scan").openConnection() as HttpURLConnection
                conn.connectTimeout = 3000
                conn.readTimeout = 9000
                val text = conn.inputStream.bufferedReader().readText()
                conn.disconnect()
                val arr = JSONArray(text)
                val out = ArrayList<WifiNetwork>(arr.length())
                for (i in 0 until arr.length()) {
                    val o = arr.getJSONObject(i)
                    out.add(
                        WifiNetwork(
                            ssid = o.optString("ssid", ""),
                            rssi = o.optInt("rssi", -99),
                            auth = o.optString("auth", "SEC"),
                            open = o.optBoolean("open", false)
                        )
                    )
                }
                out
            } catch (_: Exception) {
                null
            }
        }

        fun connectWifi(host: String, ssid: String, pass: String, port: Int = 80): Boolean {
            return try {
                val conn = URL("http://$host:$port/api/connect").openConnection() as HttpURLConnection
                conn.requestMethod = "POST"
                conn.connectTimeout = 3000
                conn.readTimeout = 4000
                conn.doOutput = true
                conn.setRequestProperty("Content-Type", "application/json")
                val body = JSONObject().put("ssid", ssid).put("pass", pass).toString()
                conn.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
                val ok = conn.responseCode in 200..299
                conn.disconnect()
                ok
            } catch (_: Exception) {
                false
            }
        }

        fun postMode(host: String, mode: String, port: Int = 80): Boolean {
            return try {
                val conn = URL("http://$host:$port/api/mode").openConnection() as HttpURLConnection
                conn.requestMethod = "POST"
                conn.connectTimeout = 2000
                conn.readTimeout = 2000
                conn.doOutput = true
                conn.setRequestProperty("Content-Type", "application/json")
                conn.outputStream.use { it.write("{\"mode\":\"$mode\"}".toByteArray()) }
                val ok = conn.responseCode in 200..299
                conn.disconnect()
                ok
            } catch (_: Exception) {
                false
            }
        }
    }
}
