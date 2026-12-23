package org.sapidroid.tts

import java.io.File
import java.io.RandomAccessFile
import java.nio.file.Files
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SappleVoicesCacheTest {
    @Test fun verifiedBundleChecksBothSizeAndHash() {
        val dir = Files.createTempDirectory("sapple-cache").toFile()
        val file = File(dir, "small.bin").apply { writeText("x") }
        val goodHash = "2d711642b726b04401627ca9fbac32f5c8530fb1903cc4db02258717921a4881"
        try {
            assertTrue(SappleVoices.verifiedBundle(file, 1, goodHash))
            assertFalse("wrong length", SappleVoices.verifiedBundle(file, 2, goodHash))
            assertFalse("wrong hash", SappleVoices.verifiedBundle(file, 1, SappleVoices.SHA256))
        } finally {
            file.delete()
            dir.delete()
        }
    }

    @Test fun cachedBundleRejectsCorrectSizeWithWrongContent() {
        val dir = Files.createTempDirectory("sapple-cache").toFile()
        val file = File(dir, "Sapple.ipa")
        RandomAccessFile(file, "rw").use { it.setLength(SappleVoices.BYTES) }
        try {
            assertNull("size-only cache check accepted an altered bundle", SappleVoices.cachedBundle(file))
            assertFalse(SappleVoices.verifiedBundle(file, SappleVoices.BYTES, SappleVoices.SHA256))
        } finally {
            file.delete()
            dir.delete()
        }
    }
}
