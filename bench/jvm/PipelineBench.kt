import android.content.Intent
import android.speech.tts.SynthesisCallback
import android.speech.tts.SynthesisRequest
import org.sapidroid.tts.StreamingText
import org.sapidroid.tts.SapiDroidService
import org.sapidroid.tts.SapiDroidWorkerService
import org.sapidroid.tts.SapiDroidWorkers
import org.sapidroid.tts.FakeNative
import java.io.File
import java.util.Arrays

/** One synthesis callback that records when the platform got start / first audio / done. */
class Recorder(private val callStart: Long) : SynthesisCallback {
    var startNs = -1L
    var firstAudioNs = -1L
    var doneNs = -1L
    var errorNs = -1L
    var bytes = 0L
    var chunks = 0
    var sampleRate = 0
    override fun getMaxBufferSize(): Int = 4096
    override fun start(sampleRateInHz: Int, audioFormat: Int, channelCount: Int): Int {
        if (startNs < 0) { startNs = System.nanoTime() - callStart; sampleRate = sampleRateInHz }
        return 0
    }
    override fun audioAvailable(buffer: ByteArray, offset: Int, length: Int): Int {
        if (firstAudioNs < 0) firstAudioNs = System.nanoTime() - callStart
        bytes += length
        chunks++
        return 0
    }
    override fun done() { doneNs = System.nanoTime() - callStart }
    override fun error() { errorNs = System.nanoTime() - callStart }
}

fun median(a: DoubleArray): Double { val s = a.clone(); Arrays.sort(s); return s[s.size / 2] }
fun p95(a: DoubleArray): Double { val s = a.clone(); Arrays.sort(s); return s[((s.size - 1) * 0.95 + 0.5).toInt().coerceAtMost(s.size - 1)] }

fun main() {
    val root = File("/tmp/sdpipeline")
    root.mkdirs()
    File("/tmp/sdpipeline-cache").mkdirs()
    File(root, "voice").mkdirs()
    File(root, "sapi4").mkdirs(); File(root, "sapi4/msttssyn.dll").writeText("x")
    File(root, "sapi5").mkdirs()
    File(root, "anna").mkdirs()

    val worker = SapiDroidWorkerService()
    worker.onCreate()
    val binder = worker.onBind(Intent())
    SapiDroidWorkers.current = binder as org.sapidroid.tts.IZiraWorker
    val service = SapiDroidService()
    service.onCreate()
    // Let the service's background worker-warmup thread finish; do not depend on a fixed sleep.
    val warmDeadline = System.nanoTime() + 5_000_000_000L
    while (SapiDroidWorkers.acquires == 0 && System.nanoTime() < warmDeadline) Thread.sleep(5)
    if (SapiDroidWorkers.acquires == 0) throw RuntimeException("service did not request a worker")

    val text = "Hello, this is a latency test."
    // Over 350 characters and several sentences, so StreamingText splits it into chunks.
    val longText = ("The quick brown fox jumps over the lazy dog while the band plays a long, steady tune. " +
        "Pack my box with five dozen liquor jugs. " +
        "How vexingly quick daft zebras jump. " +
        "Sphinx of black quartz, judge my vow. ").repeat(3)

    // Warm the JIT and the voice handle.
    repeat(40) {
        val req = SynthesisRequest().apply {
            charSequenceText = text
            speechRate = 100; pitch = 100; language = "eng"; country = "USA"
        }
        val rec = Recorder(System.nanoTime())
        val t0 = System.nanoTime()
        service.onSynthesizeText(req, rec)
        if (rec.bytes <= 0 || rec.errorNs >= 0) throw RuntimeException("request failed bytes=${rec.bytes} err=${rec.errorNs}")
    }

    val rounds = 100
    val firstAudio = DoubleArray(rounds)
    val startLat = DoubleArray(rounds)
    val total = DoubleArray(rounds)
    var bytes = 0L
    var chunks = 0
    for (i in 0 until rounds) {
        val req = SynthesisRequest().apply {
            charSequenceText = text
            speechRate = 100; pitch = 100; language = "eng"; country = "USA"
        }
        val t0 = System.nanoTime()
        val rec = Recorder(t0)
        service.onSynthesizeText(req, rec)
        if (rec.bytes <= 0 || rec.errorNs >= 0 || rec.doneNs < 0) throw RuntimeException("request failed")
        startLat[i] = (rec.startNs - 0).toDouble() / 1e6
        firstAudio[i] = rec.firstAudioNs.toDouble() / 1e6
        total[i] = rec.doneNs.toDouble() / 1e6
        bytes = rec.bytes
        chunks = rec.chunks
    }

    // Long-text chunking cost (the normalizer runs once per sentence chunk).
    val chunkRounds = 2000
    val chunkTimes = DoubleArray(chunkRounds)
    var nChunks = 0
    for (i in 0 until chunkRounds) {
        val t0 = System.nanoTime()
        nChunks = 0
        StreamingText.forEachChunk(longText) { nChunks++; true }
        chunkTimes[i] = (System.nanoTime() - t0).toDouble() / 1e3 // us
    }

    // Direct worker queue path for a long utterance (fake native, zero engine cost).
    val longFirstAudio = DoubleArray(rounds)
    for (i in 0 until rounds) {
        val req = SynthesisRequest().apply {
            charSequenceText = longText
            speechRate = 100; pitch = 100; language = "eng"; country = "USA"
        }
        val t0 = System.nanoTime()
        val rec = Recorder(t0)
        service.onSynthesizeText(req, rec)
        if (rec.bytes <= 0 || rec.errorNs >= 0 || rec.doneNs < 0) throw RuntimeException("long request failed")
        longFirstAudio[i] = rec.firstAudioNs.toDouble() / 1e6
    }

    fun j(v: Double) = String.format(java.util.Locale.US, "%.3f", v)
    println("{\"text\":\"short\",\"rounds\":$rounds,\"samples\":${FakeNative.totalSamples},\"blockSamples\":${FakeNative.blockSamples}," +
        "\"callback_start_median_ms\":${j(median(startLat))},\"callback_start_p95_ms\":${j(p95(startLat))}," +
        "\"first_audio_median_ms\":${j(median(firstAudio))},\"first_audio_p95_ms\":${j(p95(firstAudio))}," +
        "\"first_audio_min_ms\":${j(firstAudio.minOrNull() ?: 0.0)}," +
        "\"total_median_ms\":${j(median(total))},\"total_p95_ms\":${j(p95(total))}," +
        "\"bytes\":$bytes,\"chunks\":$chunks," +
        "\"long_audio_first_median_ms\":${j(median(longFirstAudio))},\"long_audio_first_p95_ms\":${j(p95(longFirstAudio))}," +
        "\"long_text_chunks\":$nChunks,\"chunk_median_us\":${j(median(chunkTimes))},\"chunk_p95_us\":${j(p95(chunkTimes))}," +
        "\"utterances\":${FakeNative.utterances},\"blocks\":${FakeNative.blocksDelivered}}")

    service.onDestroy()
    worker.onDestroy()
}
