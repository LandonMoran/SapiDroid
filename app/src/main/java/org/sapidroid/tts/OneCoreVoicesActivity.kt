package org.sapidroid.tts

import android.app.Activity
import android.app.AlertDialog
import android.os.Bundle
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.ListView
import android.widget.TextView

/**
 * The downloadable OneCore voices, grouped by language: the voice's name first,
 * then the language it speaks. A pack that is already installed says so and is
 * not offered again.
 */
class OneCoreVoicesActivity : Activity() {

    private companion object {
        private const val TAG = "SapiDroidUi"
        private const val STATUS_DEFAULT = "Choose a voice to download it."
    }

    private val ui = ActivityUi(this)
    private lateinit var jobs: ActivityJobs
    private lateinit var list: ListView
    private lateinit var status: TextView

    /** Rows are either a language heading or a pack. */
    private val rows = mutableListOf<Any>()
    private var refreshSeq = 0

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_onecore_voices)
        list = findViewById(R.id.voiceList)
        status = findViewById(R.id.voiceStatus)
        jobs = ActivityJobs()
        findViewById<Button>(R.id.closeButton).setOnClickListener { finish() }

        refresh()
    }

    /**
     * Rebuilds the list off the UI thread. [afterMessage] replaces the default
     * status line when the refresh follows a completed download.
     */
    private fun refresh(afterMessage: String? = null) {
        rows.clear()
        for ((language, packs) in OneCorePacks.all.groupBy { it.language }) {
            rows.add(language)
            rows.addAll(packs)
        }
        val snapshot = rows.toList()
        val seq = ++refreshSeq
        if (afterMessage == null) {
            status.text = STATUS_DEFAULT + System.lineSeparator() +
                System.lineSeparator() + OneCorePacks.NOTE
        }
        val app = applicationContext
        val ui = ui
        jobs.launch("sapidroid-onecore-list") {
            val labels = snapshot.map { row ->
                when (row) {
                    is String -> row.uppercase()
                    is OneCorePacks.Pack ->
                        if (oneCorePackInstalled(app, row)) "${row.voice} — ${row.language} (installed)"
                        else "${row.voice} — ${row.language} (download)"
                    else -> ""
                }
            }
            ui.post { a ->
                val self = a as OneCoreVoicesActivity
                if (seq != self.refreshSeq) return@post
                self.rows.clear()
                self.rows.addAll(snapshot)
                self.list.adapter = ArrayAdapter(self, android.R.layout.simple_list_item_1, labels)
                // Language headings are not choices.
                self.list.setOnItemClickListener { _, _, position, _ ->
                    val pack = self.rows.getOrNull(position) as? OneCorePacks.Pack
                        ?: return@setOnItemClickListener
                    self.confirm(pack)
                }
                self.status.text = afterMessage ?: (STATUS_DEFAULT + System.lineSeparator() +
                    System.lineSeparator() + OneCorePacks.NOTE)
            }
        }
    }

    private fun confirm(pack: OneCorePacks.Pack) {
        val app = applicationContext
        val ui = ui
        jobs.launch("sapidroid-onecore-check") {
            val present = oneCorePackInstalled(app, pack)
            ui.post { a ->
                val self = a as OneCoreVoicesActivity
                if (present) {
                    self.status.text = "${pack.voice} is already installed."
                    return@post
                }
                self.showDownloadDialog(pack)
            }
        }
    }

    private fun showDownloadDialog(pack: OneCorePacks.Pack) {
        AlertDialog.Builder(this)
            .setTitle("Download ${pack.voice}?")
            .setMessage(
                listOf(
                    "SapiDroid will download ${pack.voice}, Microsoft's " +
                        "${pack.language} voice, from Sapple's app bundle at " +
                        "${SappleVoices.HOST}. The download is about 200 MB and holds " +
                        "every voice below.",
                    "The voice belongs to Microsoft, is not part of SapiDroid, and is for " +
                        "your own use.",
                    "The voice's files, and ${SappleVoices.SHARED_DATA}, the shared table " +
                        "the engine reads with every voice, are unpacked into this app's " +
                        "private storage. The bundle itself is deleted when the app closes." +
                        if (pack.neural) {
                            System.lineSeparator() + System.lineSeparator() +
                                "${pack.voice} is neural, so ${pack.prefix}.nnm (its network) " +
                                "and ${pack.prefix}.tdat (its data) are downloaded and " +
                                "installed with it; without those two it could not speak."
                        } else ""
                ).joinToString(System.lineSeparator() + System.lineSeparator())
            )
            .setPositiveButton("Download") { _, _ -> download(pack) }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun download(pack: OneCorePacks.Pack) {
        status.text = "Downloading ${pack.voice}…"
        list.isEnabled = false
        val app = applicationContext
        val ui = ui
        jobs.launch("sapidroid-onecore-${pack.voice}") {
            try {
                val files = SappleVoices.installVoice(app, pack.voice, pack.prefix, pack.neural) { message ->
                    ui.post { a -> (a as OneCoreVoicesActivity).status.text = message }
                }
                val suffix = when {
                    !pack.neural -> ". Choose another, or close."
                    files.any { it.endsWith(".nnm", true) } && files.any { it.endsWith(".tdat", true) } ->
                        " with its .nnm and .tdat neural files. Choose another, or close."
                    else -> ". Choose another, or close."
                }
                ui.post { a ->
                    val self = a as OneCoreVoicesActivity
                    self.list.isEnabled = true
                    self.refresh("${pack.voice} is installed$suffix")
                }
            } catch (t: Throwable) {
                android.util.Log.e(TAG, "OneCore pack download failed", t)
                ui.post { a ->
                    val self = a as OneCoreVoicesActivity
                    self.status.text = "${pack.voice} download failed: ${t.message}"
                    self.list.isEnabled = true
                }
            }
        }
    }

    override fun onDestroy() {
        ui.close()
        jobs.close()
        super.onDestroy()
    }
}
