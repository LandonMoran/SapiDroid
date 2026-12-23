package org.sapidroid.tts

import com.sun.net.httpserver.HttpServer
import java.io.File
import java.net.InetSocketAddress
import java.nio.file.Files
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class DownloadCheckTest {
    @Test fun fullResponseResetsProgressForAResumedPartialFile() {
        val body = "0123456789".toByteArray()
        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/file") { exchange ->
            exchange.sendResponseHeaders(200, body.size.toLong())
            exchange.responseBody.use { it.write(body) }
        }
        server.start()
        val dir = Files.createTempDirectory("download-check").toFile()
        val dest = File(dir, "voice.bin")
        dest.writeText("stale")
        val progress = mutableListOf<Pair<Long, Long>>()
        try {
            downloadResumable(
                "http://127.0.0.1:${server.address.port}/file",
                dest, body.size.toLong(), 5_000, "test"
            ) { done, total -> progress += done to total }
            assertEquals("0123456789", dest.readText())
            assertTrue("progress was reported", progress.isNotEmpty())
            assertTrue("progress must never exceed the expected size", progress.all { it.first <= body.size })
            assertEquals(body.size.toLong(), progress.last().first)
        } finally {
            server.stop(0)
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
