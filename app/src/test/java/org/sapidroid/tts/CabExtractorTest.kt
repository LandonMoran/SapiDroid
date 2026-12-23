package org.sapidroid.tts

import java.io.ByteArrayOutputStream
import java.io.File
import java.nio.file.Files
import java.util.zip.Deflater
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertThrows
import org.junit.Test

class CabExtractorTest {
    private fun cabinet(data: ByteArray, declaredSize: Int, folder: Int = 0): ByteArray {
        val deflater = Deflater(Deflater.DEFAULT_COMPRESSION, true)
        val compressed = ByteArray(1024)
        val count = try {
            deflater.setInput(data)
            deflater.finish()
            deflater.deflate(compressed)
        } finally {
            deflater.end()
        }
        val out = ByteArrayOutputStream()
        fun u16(n: Int) { out.write(n and 255); out.write((n ushr 8) and 255) }
        fun u32(n: Int) { u16(n and 65535); u16(n ushr 16) }
        out.write("MSCF".toByteArray())
        u32(0); u32(0); u32(0); u32(44); u32(0)
        out.write(3); out.write(1); u16(1); u16(1); u16(0); u16(0); u16(0)
        u32(62); u16(1); u16(1)
        u32(declaredSize); u32(0); u16(folder); u16(0); u16(0); u16(0)
        out.write('x'.code); out.write(0)
        u32(0); u16(count + 2); u16(declaredSize)
        out.write('C'.code); out.write('K'.code); out.write(compressed, 0, count)
        return out.toByteArray()
    }

    private fun deflated(data: ByteArray): ByteArray {
        val deflater = Deflater(Deflater.DEFAULT_COMPRESSION, true)
        val out = ByteArray(2048)
        try {
            deflater.setInput(data)
            deflater.finish()
            return out.copyOf(deflater.deflate(out))
        } finally {
            deflater.end()
        }
    }

    /** One-folder MSZIP cabinet with nonzero CBHEADER reserve fields. */
    private fun reservedCabinet(
        files: List<Pair<String, ByteArray>>,
        blockSizes: List<Int>,
        cbCFHeader: Int = 2,
        cbCFFolder: Int = 1,
        cbCFData: Int = 3
    ): ByteArray {
        val folderData = ByteArrayOutputStream()
        for ((_, bytes) in files) folderData.write(bytes)
        val data = folderData.toByteArray()
        val blocks = mutableListOf<Pair<ByteArray, Int>>()
        var off = 0
        for (size in blockSizes) {
            val chunk = data.copyOfRange(off, off + size)
            blocks += deflated(chunk) to size
            off += size
        }
        val coffFiles = 36 + 4 + cbCFHeader + (8 + cbCFFolder)
        val fileDirSize = files.sumOf { 16 + it.first.length + 1 + cbCFFolder }
        val folderStart = coffFiles + fileDirSize
        val out = ByteArrayOutputStream()
        fun u16(n: Int) { out.write(n and 255); out.write((n ushr 8) and 255) }
        fun u32(n: Int) { u16(n and 65535); u16(n ushr 16) }
        out.write("MSCF".toByteArray())
        u32(0); u32(0); u32(0); u32(coffFiles); u32(0)
        out.write(3); out.write(1); u16(1); u16(files.size); u16(4); u16(0); u16(0)
        u16(cbCFHeader); out.write(cbCFFolder); out.write(cbCFData)
        repeat(cbCFHeader) { out.write(0x5a) }
        u32(folderStart); u16(blocks.size); u16(1)
        repeat(cbCFFolder) { out.write(0x6b) }
        var fileOff = 0
        for ((name, bytes) in files) {
            u32(bytes.size); u32(fileOff); u16(0); u16(0); u16(0); u16(0)
            out.write(name.toByteArray(Charsets.ISO_8859_1)); out.write(0)
            repeat(cbCFFolder) { out.write(0x7c) }
            fileOff += bytes.size
        }
        for ((comp, size) in blocks) {
            u32(0); u16(comp.size + 2); u16(size)
            out.write('C'.code); out.write('K'.code); out.write(comp)
            repeat(cbCFData) { out.write(0x8d) }
        }
        return out.toByteArray()
    }

    @Test
    fun extractsCabinetWithReservedHeaderFolderAndDataFields() {
        val dir = Files.createTempDirectory("cab-reserve").toFile()
        try {
            val data = ByteArray(24) { (it * 7 + 1).toByte() }
            val files = listOf("first" to data.copyOfRange(0, 12), "second" to data.copyOfRange(12, 24))
            val cab = File(dir, "reserved.cab")
            cab.writeBytes(reservedCabinet(files, listOf(16, 8)))
            val extracted = CabExtractor.extract(cab, { name ->
                if (name == "first" || name == "second") "out_$name" else null
            }, dir)
            assertArrayEquals(data.copyOfRange(0, 12), File(dir, "out_first").readBytes())
            assertArrayEquals(data.copyOfRange(12, 24), File(dir, "out_second").readBytes())
            org.junit.Assert.assertEquals(setOf("out_first", "out_second"), extracted.map { it.name }.toSet())
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun rejectsUnterminatedCabinetName() {
        val dir = Files.createTempDirectory("cab-name").toFile()
        try {
            val comp = deflated("x".toByteArray())
            val nameBytes = 5000
            val folderStart = 36 + 8 + 16 + nameBytes
            val out = ByteArrayOutputStream()
            fun u16(n: Int) { out.write(n and 255); out.write((n ushr 8) and 255) }
            fun u32(n: Int) { u16(n and 65535); u16(n ushr 16) }
            out.write("MSCF".toByteArray())
            u32(0); u32(0); u32(0); u32(44); u32(0)
            out.write(3); out.write(1); u16(1); u16(1); u16(0); u16(0); u16(0)
            u32(folderStart); u16(1); u16(1)
            u32(1); u32(0); u16(0); u16(0); u16(0); u16(0)
            repeat(nameBytes) { out.write('A'.code) }
            u32(0); u16(comp.size + 2); u16(1)
            out.write('C'.code); out.write('K'.code); out.write(comp)
            val cab = File(dir, "badname.cab")
            cab.writeBytes(out.toByteArray())
            assertThrows(java.io.IOException::class.java) {
                CabExtractor.extract(cab, { "x" }, dir)
            }
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun extractsValidBlockAndRejectsOversizedBlock() {
        val dir = Files.createTempDirectory("cab-test").toFile()
        try {
            val data = "spoken voice data".toByteArray()
            val cab = File(dir, "test.cab")
            cab.writeBytes(cabinet(data, data.size))
            val files = CabExtractor.extract(cab, { "voice" }, dir)
            assertArrayEquals(data, files.single().readBytes())
            cab.writeBytes(cabinet(data, data.size - 1))
            assertThrows(java.io.IOException::class.java) {
                CabExtractor.extract(cab, { "voice" }, dir)
            }
            cab.writeBytes(cabinet(data, data.size, folder = 1))
            assertThrows(java.io.IOException::class.java) {
                CabExtractor.extract(cab, { "voice" }, dir)
            }
        } finally {
            dir.deleteRecursively()
        }
    }
}
