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
        try {
            connection = (URL(url).openConnection() as HttpURLConnection).apply {
                instanceFollowRedirects = true
                connectTimeout = 30_000
                readTimeout = readTimeoutMs
                setRequestProperty("User-Agent", "SapiDroid")
                if (dest.length() > 0) setRequestProperty("Range", "bytes=${dest.length()}-")
            }
            val code = connection.responseCode
            if (code !in 200..299 && code != 206) {
                throw IOException("download failed: HTTP $code")
            }
            val total = if (expected > 0) expected else connection.contentLengthLong
            val append = dest.length() > 0 && code == 206
            var done = if (append) dest.length() else 0L
            connection.inputStream.use { input ->
                FileOutputStream(dest, append).use { output ->
                    val buf = ByteArray(1 shl 16)
                    while (true) {
                        val n = input.read(buf)
                        if (n < 0) break
                        output.write(buf, 0, n)
                        done += n
                        progress(done, total)
                    }
                }
            }
        } catch (t: IOException) {
            Log.w(DATA_TAG, "$logLabel attempt $attempt ended: ${t.message}")
            if (attempt >= 4) throw t
        } finally {
            connection?.disconnect()
        }
    }
}
