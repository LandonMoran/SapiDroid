package android.speech.tts;
import android.app.Service;
public abstract class TextToSpeechService extends Service {
    public abstract void onSynthesizeText(SynthesisRequest request, SynthesisCallback callback);
    public String[] onGetLanguage(){ return new String[]{"eng","USA",""}; }
    public int onIsLanguageAvailable(String lang, String country, String variant){ return 0; }
    public int onLoadLanguage(String lang, String country, String variant){ return 0; }
    public String onGetDefaultVoiceNameFor(String lang, String country, String variant){ return ""; }
    public int onIsValidVoiceName(String voiceName){ return 0; }
    public int onLoadVoice(String voiceName){ return 0; }
    public java.util.List<Voice> onGetVoices(){ return new java.util.ArrayList<>(); }
}
