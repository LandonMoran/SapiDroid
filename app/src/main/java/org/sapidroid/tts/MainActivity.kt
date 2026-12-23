package org.sapidroid.tts

import android.app.Activity
import android.content.Context
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.speech.tts.TextToSpeech
import android.speech.tts.UtteranceProgressListener
import android.speech.tts.Voice
import android.view.View
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.Spinner
import android.widget.TextView
import java.lang.ref.WeakReference

/** Drops UI updates after its owner has closed; late or queued callbacks do nothing. */
internal class UiCallbackGate(private val post: (Runnable) -> Unit) {
    @Volatile private var open = true
    val isOpen: Boolean get() = open
    fun close() { open = false }
    fun post(action: () -> Unit) {
        if (!open) return
        post(Runnable { if (open) action() })
    }
}

/**
 * Posts UI work to the main thread without holding its Activity strongly, so background
 * work cannot keep an Activity alive after it finishes. Callback code receives the live
 * Activity only while it is running on the main thread.
 */
internal class ActivityUi(activity: Activity) {
    private val owner = WeakReference(activity)
    private val main = Handler(Looper.getMainLooper())
    private val gate = UiCallbackGate { main.post(it) }

    fun post(action: (Activity) -> Unit) {
        gate.post {
            val a = owner.get()
            if (a != null && !a.isFinishing && !a.isDestroyed) action(a)
        }
    }

    fun close() {
        gate.close()
        main.removeCallbacksAndMessages(null)
        owner.clear()
    }
}

/** Runs named background work and reports once when all of it has finished after close(). */
internal class ActivityJobs(private val onIdle: () -> Unit = {}) {
    private val lock = Any()
    private var active = 0
    private var idlePending = false

    fun launch(name: String, work: () -> Unit) {
        synchronized(lock) { active++ }
        Thread({
            try {
                work()
            } finally {
                val idle = synchronized(lock) {
                    active--
                    if (active == 0 && idlePending) {
                        idlePending = false
                        true
                    } else false
                }
                if (idle) onIdle()
            }
        }, name).start()
    }

    fun close() {
        val idle = synchronized(lock) {
            idlePending = true
            if (active == 0) {
                idlePending = false
                true
            } else false
        }
        if (idle) onIdle()
    }
}

/** Builds the installed-data summary without touching views or running on the UI thread. */
internal fun voiceStatusText(context: Context): String {
    val store = DeviceStorage.context(context).filesDir
    val oneCore = java.io.File(store, "voice")
    val s4 = java.io.File(store, "sapi4")
    val s5 = java.io.File(store, "sapi5")
    fun has(dir: java.io.File, name: String) = java.io.File(dir, name).let { it.isFile && it.length() > 0 }
    val sep = System.lineSeparator() + System.lineSeparator()
    return buildString {
        append("OneCore: ")
        append(
            listOf("David", "Zira", "Mark").joinToString(", ") { name ->
                if (has(oneCore, "M1033$name.APM")) name else "$name missing"
            }
        )
        if (!has(oneCore, SappleVoices.SHARED_DATA)) append("; shared data missing")
        append(sep + "Anna: ")
        append(if (has(java.io.File(store, "anna"), "M1033DSK.CSD")) "installed" else "not installed")
        append(sep + "SAPI 4: ")
        val sapi4 = has(s4, "msttssyn.dll") && has(s4, "sam.vce") &&
            has(s4, "male.vce") && has(s4, "female.vce")
        append(if (sapi4) "installed" else "not installed")
        append(sep + "SAPI 5: ")
        val count = VoiceCatalog.sapi5Files.count { has(s5, it) }
        append(
            if (count == VoiceCatalog.sapi5Files.size) "installed"
            else "$count of ${VoiceCatalog.sapi5Files.size} files"
        )
    }
}

/** True when a OneCore pack's own files and the shared table are usable on disk. */
internal fun oneCorePackInstalled(voiceDir: java.io.File, pack: OneCorePacks.Pack): Boolean {
    /* The bundle spells its file names in mixed case (Sarah's .nnm/.tdat are lower case), so the
     * look-up is case-insensitive. */
    val files = voiceDir.listFiles()?.associateBy { it.name.lowercase() } ?: return false
    fun has(name: String) = files[name.lowercase()]?.let { it.isFile && it.length() > 0 } == true
    if (!has("M1033${pack.voice}.APM") || !has("M1033${pack.voice}.INI") ||
        !has(SappleVoices.SHARED_DATA)) return false
    if (pack.neural) return has("M1033${pack.voice}.nnm") && has("M1033${pack.voice}.tdat")
    return true
}

internal fun oneCorePackInstalled(context: Context, pack: OneCorePacks.Pack): Boolean =
    oneCorePackInstalled(java.io.File(DeviceStorage.context(context).filesDir, "voice"), pack)

/** Settings and a test line. The voice data is staged into the app's external files folder. */
class MainActivity : Activity() {

    companion object {
        private const val TAG = "SapiDroidUi"
        private const val EXTRA_AUTOSPEAK = "autospeak"
        private const val EXTRA_VOICE = "voice"
        private const val ENGINE_PACKAGE = "org.sapidroid.tts"
    }

    private val ui = ActivityUi(this)
    private lateinit var jobs: ActivityJobs
    private var tts: TextToSpeech? = null
    private lateinit var statusText: TextView
    private lateinit var resultText: TextView
    private lateinit var voiceSpinner: Spinner

    /** The voices whose data is on the device, in the picker's order. */
    private var voices: List<VoiceCatalog.Info> = emptyList()

    /** The picker's choice, kept while the picker itself is rebuilt. */
    private var selectedVoice: String? = null
    private var refreshingVoices = false
    private var engineReady = false
    private var refreshSeq = 0

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        statusText = findViewById(R.id.statusText)
        resultText = findViewById(R.id.resultText)
        voiceSpinner = findViewById(R.id.voiceSpinner)
        val app = applicationContext
        val ui = ui
        jobs = ActivityJobs {
            Thread({ SappleVoices.dropCache(app) }, "sapidroid-cache-drop").start()
        }
        // Carry installed voices into device-protected storage once, so the
        // engine also works during Direct Boot (lock screen before unlock).
        jobs.launch("sapidroid-storage-migrate") {
            DeviceStorage.migrateIfNeeded(app)
            ui.post { a -> (a as MainActivity).refreshVoiceUi() }
        }
        voiceSpinner.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(
                parent: AdapterView<*>?,
                view: View?,
                position: Int,
                id: Long
            ) {
                if (refreshingVoices) return
                val info = voices.getOrNull(position) ?: return
                selectedVoice = info.label
                useVoice(info)
            }

            override fun onNothingSelected(parent: AdapterView<*>?) {}
        }
        android.util.Log.i(TAG, "debug=${BuildConfig.DEBUG} download=${intent.getBooleanExtra("download", false)} extras=${intent.extras}")

        findViewById<Button>(R.id.speakButton).setOnClickListener { speakTest() }
        val exportProfile = findViewById<Button>(R.id.exportProfileButton)
        if (BuildConfig.PROFILE) {
            exportProfile.visibility = View.VISIBLE
            exportProfile.setOnClickListener { exportProfileLog() }
        }
        findViewById<Button>(R.id.getSapi5Button).setOnClickListener { confirmSapi5Download() }
        findViewById<Button>(R.id.getAnnaButton).setOnClickListener { confirmAnnaDownload() }
        findViewById<Button>(R.id.oneCoreVoicesButton).setOnClickListener {
            startActivity(android.content.Intent(this, OneCoreVoicesActivity::class.java))
        }
        findViewById<Button>(R.id.getSapi4Button).setOnClickListener { confirmSapi4Download() }

        // Headless test hook, independent of the engine: --es getdata anna|sapi4|sapi5
        if (BuildConfig.DEBUG) {
            when (intent.getStringExtra("getdata")) {
                "anna" -> downloadAnna()
                "sapi4" -> downloadSapi4()
                "sapi5" -> downloadSapi5()
                "onecore" -> {
                    val requested = intent.getStringExtra("voice")
                    val pack = requested?.let { OneCorePacks.byVoice(it) }
                    if (pack != null) {
                        jobs.launch("sapidroid-pack") {
                            try {
                                SappleVoices.installVoice(app, pack.voice, pack.prefix, pack.neural) { m ->
                                    ui.post { a -> (a as MainActivity).resultText.text = m }
                                }
                                ui.post { a ->
                                    val self = a as MainActivity
                                    self.resultText.text = "${pack.voice} installed."
                                    self.refreshVoiceUi()
                                }
                            } catch (t: Throwable) {
                                android.util.Log.e(TAG, "pack failed", t)
                                ui.post { a -> (a as MainActivity).resultText.text = "failed: ${t.message}" }
                            }
                        }
                    }
                }
            }
        }

        tts = TextToSpeech(this, { status ->
            if (isFinishing || isDestroyed) return@TextToSpeech
            engineReady = status == TextToSpeech.SUCCESS
            if (status == TextToSpeech.SUCCESS) {
                resultText.text = "Engine ready."
                selectedVoice?.let { name -> VoiceCatalog.infoFor(name)?.let { useVoice(it, announce = false) } }
                if (BuildConfig.DEBUG) {
                    intent.getStringExtra("localexe")?.let { installFromLocalExe(it) }
                    if (intent.getBooleanExtra("download", false)) downloadSapi5()
                }
                tryAutospeak()
            } else {
                resultText.text = "Engine init failed ($status)."
            }
        }, ENGINE_PACKAGE)

        tts?.setOnUtteranceProgressListener(object : UtteranceProgressListener() {
            override fun onStart(id: String?) {
                showResult(getString(R.string.speak_started))
            }

            override fun onDone(id: String?) {
                showResult(getString(R.string.speak_done))
            }

            override fun onError(id: String?, errorCode: Int) {
                val message = if (errorCode == TextToSpeech.ERROR_SYNTHESIS) {
                    getString(R.string.speak_failed)
                } else {
                    getString(R.string.speak_error, errorCode)
                }
                showResult(message, announce = true)
            }

            // Still abstract in UtteranceProgressListener; Android calls the two-argument form.
            override fun onError(id: String?) = onError(id, TextToSpeech.ERROR_SYNTHESIS)

            override fun onStop(id: String?, interrupted: Boolean) {
                showResult(getString(R.string.speak_stopped))
            }
        })
    }

    override fun onResume() {
        super.onResume()
        refreshVoiceUi()
    }

    /** Reads the installed voices and status off the UI thread, then rebuilds the picker. */
    private fun refreshVoiceUi() {
        val seq = ++refreshSeq
        val previous = selectedVoice
        val app = applicationContext
        val ui = ui
        jobs.launch("sapidroid-refresh-voices") {
            val installed = VoiceCatalog.installed(app)
            val saved = VoiceCatalog.savedVoice(app, installed)?.label
            val status = voiceStatusText(app)
            ui.post { a ->
                val self = a as MainActivity
                if (seq != self.refreshSeq) return@post
                self.statusText.text = status
                self.voices = installed
                val restored = self.voices.indexOfFirst { it.label == previous }
                val savedIndex = self.voices.indexOfFirst { it.label == saved }
                val preferred = self.voices.indexOfFirst { it.name == VoiceCatalog.defaultVoice }
                val index = when {
                    restored >= 0 -> restored
                    savedIndex >= 0 -> savedIndex
                    preferred >= 0 -> preferred
                    else -> 0
                }
                self.refreshingVoices = true
                try {
                    val labels = self.voices.map { it.label }
                    val adapter = ArrayAdapter(
                        self,
                        android.R.layout.simple_spinner_item,
                        if (labels.isEmpty()) listOf(self.getString(R.string.no_voices)) else labels
                    )
                    adapter.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item)
                    self.voiceSpinner.adapter = adapter
                    self.voiceSpinner.isEnabled = self.voices.isNotEmpty()
                    if (self.voices.isNotEmpty()) self.voiceSpinner.setSelection(index)
                    self.selectedVoice = self.voices.getOrNull(index)?.label
                } finally {
                    self.refreshingVoices = false
                }
                // The picker's choice is the engine's default, so other apps (Backtalk
                // among them) speak with it from their next utterance.
                if (self.engineReady) self.voices.getOrNull(index)?.let { self.useVoice(it, announce = false) }
            }
        }
    }

    /** Hands an installed voice to the engine, remembers it, says if it would not take it. */
    private fun useVoice(info: VoiceCatalog.Info, announce: Boolean = true) {
        val engine = tts ?: return
        if (!engineReady) return
        val voice = Voice(
            info.label,
            info.locale,
            Voice.QUALITY_HIGH,
            Voice.LATENCY_NORMAL,
            false,
            emptySet()
        )
        val result = engine.setVoice(voice)
        if (result == TextToSpeech.SUCCESS) {
            VoiceCatalog.saveVoice(this, info)
            if (announce) showResult(getString(R.string.voice_selected, info.label))
        } else if (announce) {
            showResult(getString(R.string.voice_refused, info.label), announce = true)
        }
    }

    /** Shows a message, and optionally announces it so a screen reader hears it. */
    private fun showResult(message: String, announce: Boolean = false) {
        ui.post { a ->
            val self = a as MainActivity
            self.resultText.text = message
            if (announce) self.resultText.announceForAccessibility(message)
        }
    }

    /**
     * The SAPI 5 voices live in Microsoft's Speech SDK 5.1, which is only
     * available from the Internet Archive's copy of Microsoft's download. Ask
     * first, say where it comes from, then fetch and unpack it.
     */
    private fun confirmSapi5Download() {
        android.app.AlertDialog.Builder(this)
            .setTitle("Download the SAPI 5 voices?")
            .setMessage(
                listOf(
                    "SapiDroid will download Microsoft's Speech SDK 5.1 from the Internet " +
                        "Archive (web.archive.org), a saved copy of Microsoft's own " +
                        "download. It is about 71 MB.",
                    "It contains the SAPI 5 voices Sam, Mike and Mary. Those voices " +
                        "belong to Microsoft, are not part of SapiDroid, and are for " +
                        "your own use.",
                    "The download is unpacked into this app's private storage and " +
                        "the downloaded file is deleted afterwards."
                ).joinToString(System.lineSeparator() + System.lineSeparator())
            )
            .setPositiveButton("Download") { _, _ -> downloadSapi5() }
            .setNegativeButton("Cancel", null)
            .show()
    }

    /**
     * The SAPI 4 voices come from the unpacked copy on GitHub, next to the
     * original 1999 installer, whose packing is damaged. Ask first and name the
     * host, the size and who owns the voices.
     */
    private fun confirmSapi4Download() {
        android.app.AlertDialog.Builder(this)
            .setTitle("Download the SAPI 4 voices?")
            .setMessage(
                listOf(
                    "SapiDroid will download the SAPI 4 voices from GitHub " +
                        "(github.com), where the files from Microsoft's old installer " +
                        "are published unpacked. They are about 6.5 MB.",
                    "The voices are Sam, Mike and Mary. They belong to Microsoft, are " +
                        "not part of SapiDroid, and are for your own use.",
                    "They are saved in this app's private storage, and each file is " +
                        "checked against Microsoft's copy before it is used."
                ).joinToString(System.lineSeparator() + System.lineSeparator())
            )
            .setPositiveButton("Download") { _, _ -> downloadSapi4() }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun downloadSapi4() {
        findViewById<Button>(R.id.getSapi4Button).isEnabled = false
        val app = applicationContext
        val ui = ui
        jobs.launch("sapidroid-sapi4-download") {
            try {
                val names = VoiceDataInstaller.installSapi4(app) { message ->
                    ui.post { a -> (a as MainActivity).resultText.text = message }
                }
                ui.post { a ->
                    val self = a as MainActivity
                    self.resultText.text = "SAPI 4 voices installed: ${names.joinToString(", ")}"
                    self.findViewById<Button>(R.id.getSapi4Button).isEnabled = true
                    self.refreshVoiceUi()
                }
            } catch (t: Throwable) {
                android.util.Log.e(TAG, "SAPI 4 download failed", t)
                ui.post { a ->
                    val self = a as MainActivity
                    self.resultText.text = "SAPI 4 download failed: ${t.message}"
                    self.findViewById<Button>(R.id.getSapi4Button).isEnabled = true
                }
            }
        }
    }

    /**
     * Anna comes out of Sapple's bundle: Microsoft's own files, carried there
     * for personal use. Name the host, the size and the owner before fetching.
     */
    private fun confirmAnnaDownload() {
        android.app.AlertDialog.Builder(this)
            .setTitle("Download Microsoft Anna?")
            .setMessage(
                listOf(
                    "SapiDroid will download Anna from Sapple's app bundle at " +
                        "${SappleVoices.HOST}. It is about 200 MB and holds Anna and " +
                        "the English OneCore voices.",
                    "Anna is the voice of Windows Vista and 7. She belongs to Microsoft, " +
                        "is not part of SapiDroid, and is for your own use.",
                    "Her files are unpacked into this app's private storage. The " +
                        "downloaded bundle stays on the phone only while this app is " +
                        "open, so the OneCore voices can come from it too, and is then " +
                        "deleted."
                ).joinToString(System.lineSeparator() + System.lineSeparator())
            )
            .setPositiveButton("Download") { _, _ -> downloadAnna() }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun downloadAnna() {
        findViewById<Button>(R.id.getAnnaButton).isEnabled = false
        val app = applicationContext
        val ui = ui
        jobs.launch("sapidroid-anna-download") {
            try {
                SappleVoices.installAnna(app) { message ->
                    ui.post { a -> (a as MainActivity).resultText.text = message }
                }
                ui.post { a ->
                    val self = a as MainActivity
                    self.resultText.text = "Anna installed."
                    self.findViewById<Button>(R.id.getAnnaButton).isEnabled = true
                    self.refreshVoiceUi()
                }
            } catch (t: Throwable) {
                android.util.Log.e(TAG, "Anna download failed", t)
                ui.post { a ->
                    val self = a as MainActivity
                    self.resultText.text = "Anna download failed: ${t.message}"
                    self.findViewById<Button>(R.id.getAnnaButton).isEnabled = true
                }
            }
        }
    }

    private fun downloadSapi5() {
        android.util.Log.i(TAG, "downloadSapi5 start")
        findViewById<Button>(R.id.getSapi5Button).isEnabled = false
        val app = applicationContext
        val ui = ui
        jobs.launch("sapidroid-sapi5-download") {
            android.util.Log.i(TAG, "download thread running")
            try {
                val names = VoiceDataInstaller.installSapi5(app) { message ->
                    ui.post { a -> (a as MainActivity).resultText.text = message }
                }
                ui.post { a ->
                    val self = a as MainActivity
                    self.resultText.text = "SAPI 5 voices installed: ${names.joinToString(", ")}"
                    self.findViewById<Button>(R.id.getSapi5Button).isEnabled = true
                    self.refreshVoiceUi()
                }
            } catch (t: Throwable) {
                android.util.Log.e(TAG, "SAPI 5 download failed", t)
                ui.post { a ->
                    val self = a as MainActivity
                    self.resultText.text = "Download failed: ${t.message}"
                    self.findViewById<Button>(R.id.getSapi5Button).isEnabled = true
                }
            }
        }
    }

    /** Debug only: run the unpacking from a file already on the device. */
    private fun installFromLocalExe(path: String) {
        val app = applicationContext
        val ui = ui
        jobs.launch("sapidroid-local-extract") {
            try {
                val names = VoiceDataInstaller.installSapi5(app, java.io.File(path)) { message ->
                    ui.post { a -> (a as MainActivity).resultText.text = message }
                }
                ui.post { a ->
                    val self = a as MainActivity
                    self.resultText.text = "Local extraction: ${names.size} files"
                    self.refreshVoiceUi()
                }
            } catch (t: Throwable) {
                android.util.Log.e(TAG, "local extraction failed", t)
                ui.post { a ->
                    (a as MainActivity).resultText.text = "Local extraction failed: ${t.message}"
                }
            }
        }
    }

    /**
     * Profiling builds only: hands the recorded per-request tables to whatever the user picks, so
     * the numbers can leave the device without a cable. The same text is at
     * `profile/profiling.txt` in the app's external files folder.
     */
    private fun exportProfileLog() {
        val text = Prof.exportText(this)
        if (text.isEmpty()) {
            showResult("No profile recorded yet: speak something first.")
            return
        }
        val share = android.content.Intent(android.content.Intent.ACTION_SEND).apply {
            type = "text/plain"
            putExtra(android.content.Intent.EXTRA_SUBJECT, "SapiDroid profile")
            putExtra(android.content.Intent.EXTRA_TEXT, text)
        }
        startActivity(android.content.Intent.createChooser(share, "Export profile log"))
        showResult("Profile log: ${text.lineSequence().count()} lines, ${text.length} bytes\n" +
            (Prof.logFile(this)?.absolutePath ?: ""))
    }

    private fun speakTest() {
        val engine = tts
        if (engine == null || !engineReady) {
            showResult(getString(R.string.engine_not_ready), announce = true)
            return
        }
        val input = findViewById<EditText>(R.id.inputText)
        val name = VoiceCatalog.infoFor(selectedVoice)?.name ?: "David"
        val text = input.text.toString().ifBlank { "SapiDroid speaking with Microsoft $name." }
        if (engine.speak(text, TextToSpeech.QUEUE_FLUSH, null, "sapidroid-test") == TextToSpeech.ERROR) {
            showResult(getString(R.string.speak_refused), announce = true)
        }
    }

    private fun tryAutospeak() {
        if (!BuildConfig.DEBUG) return
        val text = intent.getStringExtra(EXTRA_AUTOSPEAK) ?: return
        intent.getStringExtra(EXTRA_VOICE)?.let { name ->
            VoiceCatalog.infoFor(name)?.let { info ->
                selectedVoice = info.label
                useVoice(info)
            }
        }
        findViewById<EditText>(R.id.inputText).setText(text)
        android.util.Log.i(TAG, "autospeak: $text")
        tts?.speak(text, TextToSpeech.QUEUE_FLUSH, null, "sapidroid-test")
    }

    override fun onDestroy() {
        ui.close()
        jobs.close()
        tts?.shutdown()
        super.onDestroy()
    }
}
