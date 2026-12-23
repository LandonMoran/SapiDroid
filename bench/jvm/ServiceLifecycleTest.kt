import android.os.Binder
import android.speech.tts.SynthesisCallback
import android.speech.tts.SynthesisRequest
import org.sapidroid.tts.IZiraWorker
import org.sapidroid.tts.SapiDroidService
import org.sapidroid.tts.SapiDroidWorkers

/** Regression test: a request that loses its worker publish race on destroy must still end its callback. */
class Callback : SynthesisCallback {
    var errors = 0
    override fun getMaxBufferSize(): Int = 4096
    override fun start(sampleRateInHz: Int, audioFormat: Int, channelCount: Int): Int = 0
    override fun audioAvailable(buffer: ByteArray, offset: Int, length: Int): Int = 0
    override fun done() {}
    override fun error() { errors++ }
}

fun main() {
    val worker = object : IZiraWorker {
        override fun say(voice: String, ratePercent: Int, pitchPercent: Int, text: String, waitMs: Int): Int = -1
        override fun pull(requestId: Int, maxBytes: Int, waitMs: Int): ByteArray? = null
        override fun finished(requestId: Int): Boolean = false
        override fun failed(requestId: Int): Boolean = false
        override fun cancel(requestId: Int) {}
        override fun retireIfStuck(requestId: Int) {}
        override fun shutdown() {}
        override fun sampleRate(voice: String): Int = 16000
        override fun probe(voice: String): String = ""
        override fun profileTake(): String = ""
        override fun asBinder(): android.os.IBinder = Binder()
    }
    SapiDroidWorkers.current = worker
    val service = SapiDroidService()
    service.onDestroy()
    val cb = Callback()
    val req = SynthesisRequest().apply {
        charSequenceText = "Hello"
        language = "eng"
        country = "USA"
    }
    service.onSynthesizeText(req, cb)
    if (cb.errors != 1) throw AssertionError("publish failure did not report callback error (${cb.errors})")
    println("ServiceLifecycleTest: ok")
}
