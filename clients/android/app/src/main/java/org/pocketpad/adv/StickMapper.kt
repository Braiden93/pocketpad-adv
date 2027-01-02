package org.pocketpad.adv

import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

object StickMapper {
    const val BTN_SELECT   = 1 shl 0
    const val BTN_L3       = 1 shl 1
    const val BTN_R3       = 1 shl 2
    const val BTN_START    = 1 shl 3
    const val BTN_UP       = 1 shl 4
    const val BTN_RIGHT    = 1 shl 5
    const val BTN_DOWN     = 1 shl 6
    const val BTN_LEFT     = 1 shl 7
    const val BTN_L2       = 1 shl 8
    const val BTN_R2       = 1 shl 9
    const val BTN_L1       = 1 shl 10
    const val BTN_R1       = 1 shl 11
    const val BTN_TRIANGLE = 1 shl 12
    const val BTN_CIRCLE   = 1 shl 13
    const val BTN_CROSS    = 1 shl 14
    const val BTN_SQUARE   = 1 shl 15
    const val BTN_PS       = 1 shl 16

    const val IMU_NEUTRAL = 512
    const val IMU_Z_FLAT = 399 // Resting -1g on Z when flat face-up (512 - 113)

    fun clamp255(v: Double): Int = v.roundToInt().coerceIn(0, 255)
    fun clamp10(v: Double): Int = v.roundToInt().coerceIn(0, 1023)

    /**
     * 8% radial deadzone + outer saturation at 0.92 + soft circular-to-DS3-square projection.
     */
    fun mapStick(x: Float, y: Float, deadzone: Double = 0.08): Pair<Int, Int> {
        val dx = x.toDouble()
        val dy = y.toDouble()
        val mag = hypot(dx, dy)
        if (mag < deadzone) return 128 to 128
        val norm = min(1.0, (mag - deadzone) / (0.92 - deadzone))
        val sx = (dx / mag) * norm
        val sy = (dy / mag) * norm
        val ma = max(abs(sx), abs(sy))
        val boost = if (ma > 0.001) min(1.28, norm / ma) else 1.0
        val f = 1.0 + (boost - 1.0) * 0.7
        val ox = (sx * f).coerceIn(-1.0, 1.0)
        val oy = (sy * f).coerceIn(-1.0, 1.0)
        return clamp255((ox + 1.0) * 127.5) to clamp255((oy + 1.0) * 127.5)
    }

    fun packFrame(
        out: ByteArray,
        buttons: Int,
        lx: Int, ly: Int, rx: Int, ry: Int,
        l2: Int, r2: Int,
        ax: Int, ay: Int, az: Int, gz: Int
    ) {
        out[0] = 0x53
        out[1] = (buttons and 0xFF).toByte()
        out[2] = ((buttons ushr 8) and 0xFF).toByte()
        out[3] = ((buttons ushr 16) and 0x01).toByte()
        out[4] = lx.toByte()
        out[5] = ly.toByte()
        out[6] = rx.toByte()
        out[7] = ry.toByte()
        out[8] = l2.toByte()
        out[9] = r2.toByte()
        val cAx = ax and 0x3FF
        val cAy = ay and 0x3FF
        val cAz = az and 0x3FF
        val cGz = gz and 0x3FF
        out[10] = (cAx and 0xFF).toByte()
        out[11] = ((cAx ushr 8) and 0x03).toByte()
        out[12] = (cAy and 0xFF).toByte()
        out[13] = ((cAy ushr 8) and 0x03).toByte()
        out[14] = (cAz and 0xFF).toByte()
        out[15] = ((cAz ushr 8) and 0x03).toByte()
        out[16] = (cGz and 0xFF).toByte()
        out[17] = ((cGz ushr 8) and 0x03).toByte()
    }

    fun packUdpFrame(
        out: ByteArray,
        seq: Int,
        buttons: Int,
        lx: Int, ly: Int, rx: Int, ry: Int,
        l2: Int, r2: Int,
        ax: Int, ay: Int, az: Int, gz: Int
    ) {
        out[0] = 0x54
        out[1] = (seq and 0xFF).toByte()
        out[2] = ((seq ushr 8) and 0xFF).toByte()
        out[3] = (buttons and 0xFF).toByte()
        out[4] = ((buttons ushr 8) and 0xFF).toByte()
        out[5] = ((buttons ushr 16) and 0x01).toByte()
        out[6] = lx.toByte()
        out[7] = ly.toByte()
        out[8] = rx.toByte()
        out[9] = ry.toByte()
        out[10] = l2.toByte()
        out[11] = r2.toByte()
        val cAx = ax and 0x3FF
        val cAy = ay and 0x3FF
        val cAz = az and 0x3FF
        val cGz = gz and 0x3FF
        out[12] = (cAx and 0xFF).toByte()
        out[13] = ((cAx ushr 8) and 0x03).toByte()
        out[14] = (cAy and 0xFF).toByte()
        out[15] = ((cAy ushr 8) and 0x03).toByte()
        out[16] = (cAz and 0xFF).toByte()
        out[17] = ((cAz ushr 8) and 0x03).toByte()
        out[18] = (cGz and 0xFF).toByte()
        out[19] = ((cGz ushr 8) and 0x03).toByte()
    }
}
