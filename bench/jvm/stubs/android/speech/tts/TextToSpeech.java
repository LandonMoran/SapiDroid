package android.speech.tts;
public final class TextToSpeech {
    public static final int SUCCESS = 0, ERROR = -1;
    public static final int LANG_AVAILABLE = 0, LANG_COUNTRY_AVAILABLE = 1, LANG_COUNTRY_VAR_AVAILABLE = 2,
        LANG_MISSING_DATA = -1, LANG_NOT_SUPPORTED = -2;
    public static final int QUALITY_HIGH = 300, LATENCY_NORMAL = 300;
}
