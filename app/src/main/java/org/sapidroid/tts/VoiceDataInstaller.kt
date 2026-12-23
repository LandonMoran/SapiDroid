package org.sapidroid.tts

import android.content.Context
import android.util.Log
import java.io.File
import java.io.FileOutputStream

/**
 * Fetches voice data that Microsoft shipped in an installer and unpacks it into
 * the app's private folder. The files are Microsoft's; the app only ever uses
 * the user's own download.
 */
object VoiceDataInstaller {

    private const val TAG = DATA_TAG

    /** Microsoft Speech SDK 5.1, as archived by the Internet Archive. */
    const val SAPI5_URL =
        "https://web.archive.org/web/20110805062427if_/" +
            "https://download.microsoft.com/download/B/4/3/" +
            "B4314928-7B71-4336-9DE7-6FA4CF00B7B3/SpeechSDK51.exe"

    /** Approximate size, for the notice. */
    const val SAPI5_BYTES = 71_275_856L

    /**
     * The SAPI 4 voices, from the unpacked copy published on GitHub next to the
     * original installer. That installer's cabinet header is damaged, so the
     * files are fetched one at a time instead, each checked against the SHA-256
     * of the file Microsoft shipped.
     */
    const val SAPI4_BASE =
        "https://raw.githubusercontent.com/LouisGameDev/" +
            "Microsoft-Sam-Mary-Mike-TruVoice-WSAPI4/main/msttsl/"

    const val SAPI4_BYTES = 6_529_024L

    private val SAPI4_FILES = linkedMapOf(
        "msttssyn.dll" to (851_456L to
            "a8a2ddb9b82b4325e1315f481302cd5ba9edcf3742425ed582370f1b3940f731"),
        "sam.vce" to (1_623_552L to
            "7ebd8216f022db406c11064af11109d80c62d162db3ee6aef388e51fd90579b7"),
        "sam.cfg" to (7_680L to
            "63d67120fab657fe2fa995e0131734397a73e9e55497567d34cdc188fcc86a89"),
        "male.vce" to (1_939_456L to
            "516716a1b9ef27c44acdab6f1610f4cc3a0cc7a368b4e4607a87a147255990f0"),
        "male.cfg" to (26_624L to
            "a2de20cbd52e3df9937829c7e5ac16ea70245447abbe444719db396cac7cd911"),
        "female.vce" to (2_053_632L to
            "24aacb9a15a7fbcb72b26ea54c03f593e6a8b4f757145582ab0833c00462171f"),
        "female.cfg" to (26_624L to
            "5a2b7d9e47e555c4ae5d2b58f20e37c789ecf1136eb50cb06fc8d7ebd43396fc")
    )

    /**
     * Downloads the SDK, takes Data.Cab out of it, and extracts the eight voice
     * files into files/sapi5. Returns the names written.
     */
    /** True only for a complete cached installer, never a truncated one. */
    internal fun sapi5SdkComplete(file: File): Boolean = file.isFile && file.length() == SAPI5_BYTES

    fun installSapi5(
        context: Context,
        sourceExe: File? = null,
        progress: (String) -> Unit
    ): List<String> {
        val store = DeviceStorage.context(context)
        val cache = File(store.cacheDir, "sapi5-download")
        cache.mkdirs()
        val exe = File(cache, "SpeechSDK51.exe")
        val cab = File(cache, "Data.Cab")
        val extractDir = File(store.cacheDir, "sapi5-extract")

        try {
            if (sourceExe != null) {
                progress("Using the local copy…")
                val part = File(cache, "SpeechSDK51.exe.part")
                part.delete()
                try {
                    sourceExe.inputStream().use { i ->
                        FileOutputStream(part).use { o -> i.copyTo(o, 1 shl 16) }
                    }
                    java.nio.file.Files.move(
                        part.toPath(), exe.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING
                    )
                } finally {
                    part.delete()
                }
            } else if (!sapi5SdkComplete(exe)) {
                if (exe.exists() && exe.length() > SAPI5_BYTES) exe.delete()
                progress("Downloading Microsoft's Speech SDK 5.1 from archive.org…")
                downloadResumable(SAPI5_URL, exe, SAPI5_BYTES, 60_000, "download") { done, total ->
                    val pct = if (total > 0) (done * 100 / total) else 0
                    progress("Downloading from archive.org: $pct%")
                }
            }

            progress("Opening the SDK…")
            cab.delete()
            // The self-extractor is a zip behind an MZ stub whose central
            // directory offsets are relative to the zip, which Android's zip
            // readers reject. Its local headers are well formed, so walk
            // those instead: signature, sizes, name, then inflate the entry.
            val extracted = try {
                extractZipEntry(exe, "Data.Cab", cab)
            } catch (t: Throwable) {
                // A damaged cached installer must not wedge every later retry.
                exe.delete()
                throw t
            }
            if (!extracted) {
                exe.delete()
                throw java.io.IOException("no Data.Cab in the SDK")
            }

            progress("Unpacking the voices…")
            extractDir.deleteRecursively()
            if (!extractDir.mkdirs()) throw java.io.IOException("cannot create $extractDir")
            try {
                val files = CabExtractor.extract(cab, ::wantedName, extractDir)
                val names = files.map { it.name }.sorted()
                if (names.size < 8) {
                    throw java.io.IOException("only ${names.size} of 8 voice files were found")
                }
                val outDir = File(store.filesDir, "sapi5")
                if (!outDir.isDirectory && !outDir.mkdirs()) throw java.io.IOException("cannot create $outDir")
                for (name in names) {
                    java.nio.file.Files.move(
                        File(extractDir, name).toPath(),
                        File(outDir, name).toPath(),
                        java.nio.file.StandardCopyOption.REPLACE_EXISTING
                    )
                }
                Log.i(TAG, "SAPI 5 installed: $names")
                // Success: the downloaded installer and the cabinet are no longer needed.
                exe.delete()
                cab.delete()
                return names
            } catch (t: Throwable) {
                exe.delete()
                throw t
            } finally {
                extractDir.deleteRecursively()
            }
        } finally {
            cab.delete()
        }
    }

    /**
     * Fetches the seven SAPI 4 files one at a time into files/sapi4 and checks
     * each against its known SHA-256, so a partial or altered file can never
     * reach the engine. Returns the names written.
     */
    fun installSapi4(context: Context, progress: (String) -> Unit): List<String> {
        val outDir = File(DeviceStorage.context(context).filesDir, "sapi4")
        outDir.mkdirs()
        val names = mutableListOf<String>()
        var doneBytes = 0L
        for ((name, meta) in SAPI4_FILES) {
            val size = meta.first
            val sha = meta.second
            val dest = File(outDir, name)
            if (dest.exists() && dest.length() == size && sha256Hex(dest) == sha) {
                progress("Already have $name")
                doneBytes += size
                names += name
                continue
            }
            dest.delete()
            progress("Downloading $name from GitHub…")
            downloadResumable(SAPI4_BASE + name, dest, size, 60_000, "download") { done, _ ->
                val pct = ((doneBytes + done) * 100 / SAPI4_BYTES).toInt()
                progress("Downloading from GitHub: $pct%")
            }
            if (dest.length() != size || sha256Hex(dest) != sha) {
                val got = dest.length()
                dest.delete()
                throw java.io.IOException("$name did not arrive intact ($got of $size bytes)")
            }
            doneBytes += size
            names += name
        }
        Log.i(TAG, "SAPI 4 installed: $names")
        return names
    }

    /** Finds [wantedName]'s local header in an SFX zip and inflates it to [out]. */
    private fun extractZipEntry(sfx: File, wantedName: String, out: File): Boolean {
        java.io.RandomAccessFile(sfx, "r").use { raf ->
            val fileLen = raf.length()
            val buf = ByteArray(1 shl 20)
            var base = 0L
            while (base < fileLen) {
                raf.seek(base)
                val n = raf.read(buf)
                if (n <= 0) break
                var i = 0
                while (i <= n - 30) {
                    if (buf[i] == 'P'.code.toByte() && buf[i + 1] == 'K'.code.toByte() &&
                        buf[i + 2] == 3.toByte() && buf[i + 3] == 4.toByte()
                    ) {
                        val flags = u16le(buf, i + 6)
                        val method = u16le(buf, i + 8)
                        val csize = u32le(buf, i + 18).toLong() and 0xFFFFFFFFL
                        val nlen = u16le(buf, i + 26)
                        val elen = u16le(buf, i + 28)
                        if (i + 30 + nlen <= n && csize > 0 && flags and 8 == 0) {
                            val name = String(buf, i + 30, nlen, Charsets.ISO_8859_1)
                            if (name.equals(wantedName, ignoreCase = true)) {
                                if (method != 8) {
                                    throw java.io.IOException("$name is not deflated (method $method)")
                                }
                                inflateEntry(raf, base + i + 30 + nlen + elen, csize, out)
                                return true
                            }
                        }
                    }
                    i++
                }
                if (n < buf.size) break
                base += n.toLong() - 64
            }
        }
        return false
    }

    private fun inflateEntry(
        raf: java.io.RandomAccessFile,
        offset: Long,
        compressedSize: Long,
        out: File
    ) {
        raf.seek(offset)
        val inflater = java.util.zip.Inflater(true)
        val inBuf = ByteArray(1 shl 16)
        val outBuf = ByteArray(1 shl 16)
        try {
            FileOutputStream(out).use { o ->
                var remaining = compressedSize
                while (remaining > 0) {
                    val want = minOf(inBuf.size.toLong(), remaining).toInt()
                    raf.readFully(inBuf, 0, want)
                    remaining -= want
                    inflater.setInput(inBuf, 0, want)
                    while (true) {
                        val n = inflater.inflate(outBuf)
                        if (n == 0) break
                        o.write(outBuf, 0, n)
                    }
                }
                while (!inflater.finished()) {
                    val n = inflater.inflate(outBuf)
                    if (n == 0) {
                        if (inflater.finished()) break
                        throw java.io.IOException("truncated Data.Cab entry")
                    }
                    o.write(outBuf, 0, n)
                }
            }
        } finally {
            inflater.end()
        }
    }

    private fun wantedName(original: String): String? {
        val lower = original.lowercase()
        return when {
            lower.contains("sam.spd") -> "Sam.spd"
            lower.contains("sam.sdf") -> "Sam.sdf"
            lower.contains("mike.spd") -> "Mike.spd"
            lower.contains("mike.sdf") -> "Mike.sdf"
            lower.contains("mary.spd") -> "Mary.spd"
            lower.contains("mary.sdf") -> "Mary.sdf"
            lower.contains("ltts1033.lxa") -> "LTTS1033.LXA"
            lower.contains("r1033tts.lxa") -> "r1033tts.LXA"
            else -> null
        }
    }
}
