// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.viewmodel

import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.io.OutputStream
import java.util.zip.CRC32
import java.util.zip.Deflater
import java.util.zip.DeflaterOutputStream

// Android's PNG compressor may retain an alpha channel or add profile chunks.
// The host accepts only non-interlaced, 8-bit truecolor (IHDR type 2).
internal fun encodePrivacyRgb(width: Int, height: Int, readRow: (Int, IntArray) -> Unit): ByteArray {
    val output = ByteArrayOutputStream()
    val data = DataOutputStream(output)
    fun chunk(type: String, bytes: ByteArray, offset: Int = 0, length: Int = bytes.size) {
        val tag = type.encodeToByteArray()
        data.writeInt(length)
        data.write(tag)
        data.write(bytes, offset, length)
        data.writeInt(CRC32().apply { update(tag); update(bytes, offset, length) }.value.toInt())
    }
    data.writeLong(0x89504e470d0a1a0aUL.toLong())
    val header = java.nio.ByteBuffer.allocate(13).putInt(width).putInt(height).put(8).put(2)
    chunk("IHDR", header.array())
    // Write contiguous IDAT chunks as zlib produces them, without a second full-size PNG.
    val compressed = object : OutputStream() {
        override fun write(value: Int) = write(byteArrayOf(value.toByte()), 0, 1)
        override fun write(bytes: ByteArray, off: Int, len: Int) {
            if (len > 0) chunk("IDAT", bytes, off, len)
        }
    }
    val deflater = Deflater(Deflater.BEST_SPEED)
    try {
        DeflaterOutputStream(compressed, deflater, 32768).use { stream ->
            val pixels = IntArray(width)
            val row = ByteArray(1 + width * 3)
            row[0] = 1 // PNG Sub filter
            repeat(height) { y ->
                readRow(y, pixels)
                var last = 0
                var i = 1
                for (pixel in pixels) {
                    row[i++] = ((pixel ushr 16) - (last ushr 16)).toByte()
                    row[i++] = ((pixel ushr 8) - (last ushr 8)).toByte()
                    row[i++] = (pixel - last).toByte()
                    last = pixel
                }
                stream.write(row)
            }
        }
    } finally {
        deflater.end()
    }
    chunk("IEND", byteArrayOf())
    return output.toByteArray()
}
