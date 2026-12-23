package org.sapidroid.tts

import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.RandomAccessFile
import java.util.zip.Inflater

/**
 * The part of Microsoft's cabinet format that the voice-data installers need:
 * CFHEADER, CFFOLDER, CFFILE and MSZIP data blocks.
 *
 * MSZIP is raw deflate whose 32 KB dictionary carries across the blocks of one
 * folder. java.util.zip.Inflater does exactly that with setDictionary.
 */
object CabExtractor {

    private class Entry(val name: String, val folder: Int, val start: Long, val size: Long)
    private class Folder(val dataStart: Long, val blocks: Int, val compression: Int)

    /**
     * Extracts entries whose (original, usually mangled) name satisfies
     * [wanted] into [outDir]. [wanted] returns the name to write, or null.
     */
    fun extract(cab: File, wanted: (String) -> String?, outDir: File): List<File> {
        outDir.mkdirs()
        RandomAccessFile(cab, "r").use { raf ->
            val head = ByteArray(36)
            raf.readFully(head)
            if (String(head, 0, 4) != "MSCF") throw IOException("not a cabinet")
            val coffFiles = u32le(head, 16)
            val cFolders = u16le(head, 26)
            val cFiles = u16le(head, 28)
            val flags = u16le(head, 30)

            var cbCFHeader = 0
            var cbCFFolder = 0
            var cbCFData = 0
            if (flags and 0x0004 != 0) {
                val extra = ByteArray(4)
                raf.readFully(extra)
                cbCFHeader = u16le(extra, 0)
                cbCFFolder = extra[2].toInt() and 0xFF
                cbCFData = extra[3].toInt() and 0xFF
                if (cbCFHeader > 0) raf.readFully(ByteArray(cbCFHeader))
            }
            if (flags and 0x0001 != 0) { readSz(raf); readSz(raf) }
            if (flags and 0x0002 != 0) { readSz(raf); readSz(raf) }

            val folders = (0 until cFolders).map {
                val folder = ByteArray(8 + cbCFFolder)
                raf.readFully(folder)
                Folder(
                    dataStart = u32le(folder, 0).toLong() and 0xFFFFFFFFL,
                    blocks = u16le(folder, 4),
                    compression = u16le(folder, 6) and 0x000F
                )
            }

            raf.seek(coffFiles.toLong() and 0xFFFFFFFFL)
            val entries = (0 until cFiles).map {
                val fixed = ByteArray(16)
                raf.readFully(fixed)
                val size = u32le(fixed, 0).toLong() and 0xFFFFFFFFL
                val start = u32le(fixed, 4).toLong() and 0xFFFFFFFFL
                val folder = u16le(fixed, 8)
                val name = readSz(raf)
                if (cbCFFolder > 0) raf.readFully(ByteArray(cbCFFolder))
                Entry(name, folder, start, size)
            }

            // The same file can appear more than once in one cabinet (the SDK
            // ships it under two components). Keep the first of each name, or
            // the copies would be appended to each other.
            val byName = LinkedHashMap<String, Triple<Entry, String, File>>()
            for (e in entries) {
                val outName = wanted(e.name) ?: continue
                byName.putIfAbsent(outName, Triple(e, outName, File(outDir, outName)))
            }
            val targets = byName.values.toList()
            if (targets.isEmpty()) return emptyList()

            val open = HashMap<File, FileOutputStream>()
            var primaryFailure: Throwable? = null
            try {
                for (folderIndex in targets.map { it.first.folder }.distinct()) {
                    if (folderIndex !in folders.indices) {
                        throw IOException("cabinet entry references missing folder $folderIndex")
                    }
                    val folder = folders[folderIndex]
                    if (folder.compression != 1) {
                        throw IOException("cabinet compression ${folder.compression} is not MSZIP")
                    }
                    val mine = targets.filter { it.first.folder == folderIndex }
                    val lastNeeded = mine.maxOf { it.first.start + it.first.size }

                    var blockPos = folder.dataStart
                    var folderOffset = 0L
                    var dict = ByteArray(0)
                    val inflater = Inflater(true)
                    try {
                        var block = 0
                        while (block < folder.blocks && folderOffset < lastNeeded) {
                            raf.seek(blockPos)
                            val cf = ByteArray(8)
                            raf.readFully(cf)
                            val cbData = u16le(cf, 4)
                            val cbUncomp = u16le(cf, 6)
                            if (cbData < 2) throw IOException("invalid MSZIP block")
                            val payload = ByteArray(cbData)
                            raf.readFully(payload)
                            if (payload[0] != 'C'.code.toByte() || payload[1] != 'K'.code.toByte()) {
                                throw IOException("invalid MSZIP signature")
                            }
                            blockPos += 8 + cbData + cbCFData
                            block++

                            val out = ByteArray(cbUncomp)
                            var outLen = 0
                            inflater.reset()
                            if (dict.isNotEmpty()) inflater.setDictionary(dict, 0, dict.size)
                            inflater.setInput(payload, 2, cbData - 2)
                            while (!inflater.finished()) {
                                val n = inflater.inflate(out, outLen, out.size - outLen)
                                if (n == 0) {
                                    if (inflater.finished()) break
                                    throw IOException("incomplete or oversized MSZIP block")
                                } else {
                                    outLen += n
                                }
                            }
                            if (outLen != cbUncomp) throw IOException("incorrect MSZIP block size")

                            for ((entry, outName, dest) in mine) {
                                val a = maxOf(entry.start, folderOffset)
                                val b = minOf(entry.start + entry.size, folderOffset + outLen)
                                if (a < b) {
                                    val stream = open.getOrPut(dest) {
                                        dest.delete()
                                        FileOutputStream(dest)
                                    }
                                    stream.write(out, (a - folderOffset).toInt(), (b - a).toInt())
                                }
                            }
                            folderOffset += outLen

                            val combined = ByteArray(dict.size + outLen)
                            System.arraycopy(dict, 0, combined, 0, dict.size)
                            System.arraycopy(out, 0, combined, dict.size, outLen)
                            dict = if (combined.size <= 32768) combined
                            else combined.copyOfRange(combined.size - 32768, combined.size)
                        }
                        if (folderOffset < lastNeeded) throw IOException("cabinet folder is incomplete")
                    } finally {
                        inflater.end()
                    }
                }
            } catch (t: Throwable) {
                primaryFailure = t
                throw t
            } finally {
                var closeFailure: Throwable? = null
                for (s in open.values) {
                    try {
                        s.close()
                    } catch (t: Throwable) {
                        if (primaryFailure == null) {
                            if (closeFailure == null) closeFailure = t else closeFailure.addSuppressed(t)
                        }
                    }
                }
                if (primaryFailure == null && closeFailure != null) throw closeFailure
            }
            return targets.map { it.third }
        }
    }

    private fun readSz(raf: RandomAccessFile): String {
        val sb = StringBuilder()
        while (true) {
            val b = raf.read()
            if (b == 0) break
            if (b < 0) throw IOException("unterminated cabinet string")
            if (sb.length >= 4096) throw IOException("cabinet string is too long")
            sb.append(b.toChar())
        }
        return sb.toString()
    }
}
