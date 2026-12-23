package org.sapidroid.tts

import java.io.File
import java.net.InetAddress
import java.net.ServerSocket
import java.nio.file.Files
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Minimal one-request HTTP server built on java.net.ServerSocket (available on all JDKs). */
private class OneShotHttpServer(private val response: String) : AutoCloseable {
    private val socket = ServerSocket(0, 1, InetAddress.getByName("127.0.0.1"))
    val port: Int get() = socket.localPort
    private val thread = Thread {
        try {
            socket.accept().use { client ->
                val reader = client.getInputStream().bufferedReader(Charsets.ISO_8859_1)
                while (true) {
                    val line = reader.readLine() ?: break
                    if (line.isEmpty()) break
                }
                client.getOutputStream().also { out ->
                    out.write(response.toByteArray(Charsets.ISO_8859_1))
                    out.flush()
                }
            }
        } catch (_: Exception) {
        } finally {
            try { socket.close() } catch (_: Exception) {}
        }
    }.apply { isDaemon = true; start() }

    override fun close() {
        try { socket.close() } catch (_: Exception) {}
        thread.join(2_000)
    }
}

class DownloadCheckTest {
    @Test fun fullResponseResetsProgressForAResumedPartialFile() {
        val body = "0123456789"
        val server = OneShotHttpServer(
            "HTTP/1.1 200 OK\r\nContent-Length: ${body.length}\r\nConnection: close\r\n\r\n$body"
        )
        val dir = Files.createTempDirectory("download-check").toFile()
        val dest = File(dir, "voice.bin")
        dest.writeText("stale")
        val progress = mutableListOf<Pair<Long, Long>>()
        try {
            downloadResumable(
                "http://127.0.0.1:${server.port}/file",
                dest, body.length.toLong(), 5_000, "test"
            ) { done, total -> progress += done to total }
            assertEquals(body, dest.readText())
            assertTrue("progress was reported", progress.isNotEmpty())
            assertTrue("progress must never exceed the expected size", progress.all { it.first <= body.length })
            assertEquals(body.length.toLong(), progress.last().first)
        } finally {
            server.close()
            dir.deleteRecursively()
        }
    }

    @Test fun responseLargerThanExpectedFailsInsteadOfWritingExtraBytes() {
        val body = "01234567890"
        val server = OneShotHttpServer(
            "HTTP/1.1 200 OK\r\nContent-Length: ${body.length}\r\nConnection: close\r\n\r\n$body"
        )
        val dir = Files.createTempDirectory("download-check").toFile()
        val dest = File(dir, "voice.bin")
        try {
            org.junit.Assert.assertThrows(java.io.IOException::class.java) {
                downloadResumable(
                    "http://127.0.0.1:${server.port}/file",
                    dest, 10, 5_000, "test"
                ) { _, _ -> }
            }
            assertFalse("oversized response left beyond expected length", dest.length() > 10)
        } finally {
            server.close()
            dir.deleteRecursively()
        }
    }

    @Test fun wrongContentRangeForResumeIsRejected() {
        val server = OneShotHttpServer(
            "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes 0-2/13\r\n" +
                "Content-Length: 3\r\nConnection: close\r\n\r\nabc"
        )
        val dir = Files.createTempDirectory("download-check").toFile()
        val dest = File(dir, "voice.bin")
        dest.writeText("0123456789")
        try {
            org.junit.Assert.assertThrows(java.io.IOException::class.java) {
                downloadResumable(
                    "http://127.0.0.1:${server.port}/file",
                    dest, 13, 5_000, "test"
                ) { _, _ -> }
            }
            assertFalse("wrong range bytes were appended", dest.length() > 10)
        } finally {
            server.close()
            dir.deleteRecursively()
        }
    }

    @Test fun truncatedSdkCacheIsNotComplete() {
        val dir = Files.createTempDirectory("sdk-check").toFile()
        val sdk = File(dir, "SpeechSDK51.exe")
        try {
            java.io.RandomAccessFile(sdk, "rw").use { it.setLength(60_000_000L) }
            assertFalse(VoiceDataInstaller.sapi5SdkComplete(sdk))
            java.io.RandomAccessFile(sdk, "rw").use { it.setLength(VoiceDataInstaller.SAPI5_BYTES) }
            assertTrue(VoiceDataInstaller.sapi5SdkComplete(sdk))
        } finally {
            dir.deleteRecursively()
        }
    }
}
