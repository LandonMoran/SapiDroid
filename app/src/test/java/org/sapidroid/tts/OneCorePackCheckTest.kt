package org.sapidroid.tts

import java.io.File
import java.nio.file.Files
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class OneCorePackCheckTest {
    @Test fun oneCorePackNeedsItsIniBeforeItCountsAsInstalled() {
        val root = Files.createTempDirectory("onecore-pack").toFile()
        try {
            val voice = File(root, "voice").apply { mkdirs() }
            File(voice, SappleVoices.SHARED_DATA).writeText("shared")
            File(voice, "M1033David.APM").writeText("apm")
            val pack = OneCorePacks.byVoice("David")!!
            assertFalse("APM without INI must not count as installed", oneCorePackInstalled(voice, pack))
            File(voice, "M1033David.INI").writeText("ini")
            assertTrue("all voice files present", oneCorePackInstalled(voice, pack))
        } finally {
            root.deleteRecursively()
        }
    }
}
