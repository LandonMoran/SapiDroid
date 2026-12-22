package org.sapidroid.tts

import android.content.Context
import android.os.Binder
import android.os.IBinder
import java.io.File
import java.util.Locale

/** Stand-ins for the Android side of SapiDroid, so the real service and worker run on a plain JVM. */

object BuildConfig {
    const val DEBUG = false
    const val PROFILE = false
}

object NativeProfile {
    @JvmStatic fun take(): String? = ""
}

object Prof {
    inline fun <T> timed(name: String, block: () -> T): T = block()
    fun reset() {}
    fun record(context: Any?, tag: String) {}
    fun discardWorker(worker: IZiraWorker?) {}
    fun mergeWorker(worker: IZiraWorker?) {}
}

object DeviceStorage {
    var fakeContext: Context = Context(File("/tmp/sdpipeline"), File("/tmp/sdpipeline-cache"))
    fun context(any: Any?): Context = fakeContext
    fun migrateIfNeeded(any: Any?) {}
}

object VoiceCatalog {
    const val SAMPLE_RATE = 16000
    enum class Engine { ONECORE, ANNA, SAPI4, SAPI5 }
    data class Info(val engine: Engine, val name: String, val label: String, val locale: Locale = Locale.US)

    val all: List<Info> = listOf(
        Info(Engine.ONECORE, "David", "David (OneCore)"),
        Info(Engine.ONECORE, "Zira", "Zira (OneCore)"),
        Info(Engine.ANNA, "Anna", "Anna (Vista)"),
        Info(Engine.SAPI5, "Sam5", "Sam (SAPI 5)"),
        Info(Engine.SAPI4, "Sam", "Sam (SAPI 4)")
    )
    @Volatile var selected: Info = all[0]
    fun infoFor(name: String?): Info? = all.firstOrNull { it.label == name || it.name == name }
    fun savedInstalledVoice(context: Any?): Info = selected
    fun installed(context: Any?): List<Info> = all
    fun savedVoice(context: Any?, voices: List<Info>): Info = selected
    fun resolveForSynthesis(
        voices: List<Info>, saved: Info?, requested: String?, lang: String?, country: String?
    ): Info? = saved ?: voices.firstOrNull()
    fun forLocale(lang: String?, country: String?, voices: List<Info> = all): Info =
        voices.firstOrNull { it.locale.language.equals(lang, true) } ?: voices.first()
}

/** Fake native engines: deliver a fixed number of PCM bytes in JNI-sized blocks, immediately. */
object FakeNative {
    const val SAMPLE_RATE = 16000
    @Volatile var totalSamples: Int = 49120
    @Volatile var blockSamples: Int = 2048
    @Volatile var utterances: Int = 0
    @Volatile var blocksDelivered: Int = 0

    private fun speak(sink: PcmSink): Int {
        utterances++
        var left = totalSamples
        while (left > 0) {
            val n = minOf(left, blockSamples)
            sink.onPcm(ByteArray(n * 2))
            blocksDelivered++
            if (sink.isCancelled()) return 1
            left -= n
        }
        return 0
    }
    fun speakAny(sink: PcmSink): Int = speak(sink)
}

object NativeZira {
    @JvmStatic fun open(dir: String, voice: String): Long = 1L
    @JvmStatic fun close(handle: Long) {}
    @JvmStatic fun setRate(handle: Long, rate: Int) {}
    @JvmStatic fun setPitch(handle: Long, pitch: Int) {}
    @JvmStatic fun setVolume(handle: Long, volume: Int) {}
    @JvmStatic fun speak(handle: Long, text: String, sink: PcmSink): Int = FakeNative.speakAny(sink)
    @JvmStatic fun cancel(handle: Long) {}
}

object NativeAnna {
    @JvmStatic fun open(dir: String): Long = 1L
    @JvmStatic fun close(handle: Long) {}
    @JvmStatic fun setRate(handle: Long, rate: Int) {}
    @JvmStatic fun setPitch(handle: Long, pitch: Int) {}
    @JvmStatic fun setVolume(handle: Long, volume: Int) {}
    @JvmStatic fun speak(handle: Long, text: String, sink: PcmSink): Int = FakeNative.speakAny(sink)
    @JvmStatic fun cancel(handle: Long) {}
}

object NativeSapi5 {
    @JvmStatic fun open(dataDir: String, voice: String): Long = 1L
    @JvmStatic fun close(handle: Long) {}
    @JvmStatic fun setRate(handle: Long, rate: Int) {}
    @JvmStatic fun setPitch(handle: Long, pitch: Int) {}
    @JvmStatic fun setVolume(handle: Long, volume: Int) {}
    @JvmStatic fun sampleRate(handle: Long): Int = 22050
    @JvmStatic fun speak(handle: Long, text: String, sink: PcmSink): Int = FakeNative.speakAny(sink)
    @JvmStatic fun cancel(handle: Long) {}
}

object NativeSapi4 {
    @JvmStatic fun init(dllPath: String): Int = 0
    @JvmStatic fun listModes(voiceDir: String): Array<String>? = arrayOf("Sam")
    @JvmStatic fun open(voiceDir: String, mode: String): Long = 1L
    @JvmStatic fun limits(handle: Long): IntArray? = intArrayOf(100, 50, 200, 180, 80, 300)
    @JvmStatic fun sampleRate(handle: Long): Int = 22050
    @JvmStatic fun setSpeed(handle: Long, wpm: Int) {}
    @JvmStatic fun setPitch(handle: Long, pitch: Int) {}
    @JvmStatic fun speak(handle: Long, text: ByteArray, sink: PcmSink): Int = FakeNative.speakAny(sink)
    @JvmStatic fun cancel(handle: Long) {}
    @JvmStatic fun close(handle: Long) {}
}

interface IZiraWorker {
    fun say(voice: String, ratePercent: Int, pitchPercent: Int, text: String, waitMs: Int): Int
    fun pull(requestId: Int, maxBytes: Int, waitMs: Int): ByteArray?
    fun finished(requestId: Int): Boolean
    fun failed(requestId: Int): Boolean
    fun cancel(requestId: Int)
    fun shutdown()
    fun retireIfStuck(requestId: Int)
    fun sampleRate(voice: String): Int
    fun probe(voice: String): String
    fun profileTake(): String
    fun asBinder(): IBinder
    abstract class Stub : Binder(), IZiraWorker {
        override fun asBinder(): IBinder = this
    }
}

object SapiDroidWorkers {
    @Volatile var current: IZiraWorker? = null
    @Volatile var acquires: Int = 0
    fun acquire(context: Any?): IZiraWorker {
        acquires++
        return current ?: throw IllegalStateException("no worker")
    }
    fun replace(context: Any?, old: IZiraWorker): IZiraWorker = current ?: old
    fun retire(worker: IZiraWorker?) {}
}

class FallbackSpeech(service: Any?, stopped: Any?) : AutoCloseable {
    companion object {
        const val VOICE_NAME = "fallback"
        const val PARAM_DELEGATED = "delegated"
    }
    fun available(): Boolean = false
    val voice: android.speech.tts.Voice = android.speech.tts.Voice("fallback", Locale.US, 300, 300, false, emptySet())
    fun speak(text: String, rate: Int, pitch: Int, callback: android.speech.tts.SynthesisCallback): Boolean = false
    fun stop() {}
    override fun close() {}
}
