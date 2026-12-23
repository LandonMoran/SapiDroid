package org.sapidroid.tts

import java.io.File
import java.nio.file.Files
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class VoiceDataCheckTest {
    private fun write(root: File, path: String, text: String = "x") {
        File(root, path).apply { parentFile?.mkdirs(); writeText(text) }
    }

    @Test fun emptyFilesDoNotCountAsInstalledForAnyEngine() {
        val root = Files.createTempDirectory("voice-check").toFile()
        try {
                        val david = VoiceCatalog.infoFor("David (OneCore)")!!
            write(root, "voice/MSTTSLocEnUS.dat")
            write(root, "voice/M1033David.APM")
            assertFalse("INI missing", VoiceCatalog.InstalledData(root).has(david))
            write(root, "voice/m1033david.ini", "")
            assertFalse("empty lower-case INI must not count", VoiceCatalog.InstalledData(root).has(david))
            write(root, "voice/m1033david.ini")
            assertTrue("all non-empty files", VoiceCatalog.InstalledData(root).has(david))

            val sarah = VoiceCatalog.infoFor("Sarah (OneCore)")!!
            write(root, "voice/M1033Sarah.APM")
            write(root, "voice/M1033Sarah.INI")
            write(root, "voice/m1033sarah.nnm")
            assertFalse("missing TDAT", VoiceCatalog.InstalledData(root).has(sarah))
            write(root, "voice/m1033sarah.tdat", "")
            assertFalse("empty lower-case TDAT must not count", VoiceCatalog.InstalledData(root).has(sarah))
            write(root, "voice/m1033sarah.tdat")
            assertTrue("all neural files", VoiceCatalog.InstalledData(root).has(sarah))

            val anna = VoiceCatalog.infoFor("Anna (Vista)")!!
            for (ext in listOf("CSD", "IDX", "UNT", "CRT", "APL", "UDT", "TTS", "LTS", "WIH", "KEY", "HAN"))
                write(root, "anna/M1033DSK.$ext")
            assertTrue(VoiceCatalog.InstalledData(root).has(anna))
            write(root, "anna/M1033DSK.CSD", "")
            assertFalse("empty Anna file must not count", VoiceCatalog.InstalledData(root).has(anna))

            val sapi4 = VoiceCatalog.infoFor("Sam (SAPI 4)")!!
            for (name in listOf("msttssyn.dll", "sam.vce", "male.vce", "female.vce",
                    "sam.cfg", "male.cfg", "female.cfg")) write(root, "sapi4/$name")
            assertTrue(VoiceCatalog.InstalledData(root).has(sapi4))
            write(root, "sapi4/sam.vce", "")
            assertFalse("empty SAPI 4 file must not count", VoiceCatalog.InstalledData(root).has(sapi4))

            val sapi5 = VoiceCatalog.infoFor("Sam (SAPI 5)")!!
            for (name in listOf("LTTS1033.LXA", "r1033tts.LXA", "Sam.spd", "Sam.sdf"))
                write(root, "sapi5/$name")
            assertTrue(VoiceCatalog.InstalledData(root).has(sapi5))
            write(root, "sapi5/Sam.spd", "")
            assertFalse("empty SAPI 5 file must not count", VoiceCatalog.InstalledData(root).has(sapi5))
        } finally {
            root.deleteRecursively()
        }
    }
}
