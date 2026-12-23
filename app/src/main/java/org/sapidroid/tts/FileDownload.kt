package org.sapidroid.tts

import android.util.Log
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

internal const val DATA_TAG = "SapiDroidData"

/**
 * Downloads [url] to [dest], resuming a partial file, and fails unless the
 * whole [expected] size arrives. The server can end a long transfer early, so
 * a partial file is kept and picked up again rather than thrown away.
 */
internal fun downloadResumable(
    url: String,
    dest: File,
    expected: Long,
    readTimeoutMs: Int,
    logLabel: String,
    progress: (Long, Long) -> Unit
) {
    var attempt = 0
    while (dest.length() < expected) {
        if (attempt++ >= 4) {
            throw IOException("download stopped at ${dest.length()} of $expected bytes")
        }
        var connection: HttpURLConnection? = null
        var fatal = false
        try {
            val existing = dest.length()
            connection = (URL(url).openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = true
                connectTimeout = 30_000
                readTimeout = readTimeoutMs
                setRequestProperty("User-Agent", "SapiDroid")
                if (existing > 0) setRequestProperty("Range", "bytes=$existing-")
            }
            val code = connection.responseCode
            if (code !in 200..299 && code != 206) {
                throw IOException("download failed: HTTP $code")
            }
            val total = if (expected > 0) expected else connection.contentLengthLong
            val append = existing > 0 && code == 206
            if (append) {
                val contentRange = connection.getHeaderField("Content-Range")
                val rangeStart = contentRange?.trim()?.takeIf { it.startsWith("bytes ", ignoreCase = true) }
                    ?.substringAfter(' ', "")?.substringBefore('-')?.trim()?.toLongOrNull()
                if (rangeStart != existing) {
                    fatal = true
                    throw IOException("unexpected Content-Range for resume: ${contentRange ?: "missing"}")
                }
            }
            var done = if (append) existing else 0L
            connection.inputStream.use { input ->
                FileOutputStream(dest, append).use { output ->
                    val buf = ByteArray(1 shl 16)
                    var oversized = false
                    while (true) {
                        val n = input.read(buf)
                        if (n < 0) break
                        if (expected > 0 && n > expected - done) {
                            oversized = true
                            break
                        }
                        output.write(buf, 0, n)
                        done += n
                        progress(done, total)
                    }
                    if (oversized) {
                        fatal = true
                        dest.delete()
                        throw IOException("download exceeded expected size $expected")
                    }
                }
            }
        } catch (t: IOException) {
            Log.w(DATA_TAG, "$logLabel attempt $attempt ended: ${t.message}")
            if (fatal || attempt >= 4) throw t
        } finally {
            connection?.disconnect()
        }
    }
}
