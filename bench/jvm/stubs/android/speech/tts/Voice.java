package android.speech.tts;
import java.util.Locale;
import java.util.Set;
public final class Voice {
    public static final int QUALITY_HIGH = 300, LATENCY_NORMAL = 300;
    public final String name; public final Locale locale;
    public Voice(String name, Locale locale, int quality, int latency, boolean networked, Set<String> features){
        this.name=name; this.locale=locale;
    }
}
