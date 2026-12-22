package android.speech.tts;
import android.os.Bundle;
public class SynthesisRequest {
    public CharSequence charSequenceText;
    public int speechRate = 100, pitch = 100;
    public String voiceName, language, country;
    public Bundle params = new Bundle();
    public CharSequence getCharSequenceText(){ return charSequenceText; }
    public int getSpeechRate(){ return speechRate; }
    public int getPitch(){ return pitch; }
    public String getVoiceName(){ return voiceName; }
    public String getLanguage(){ return language; }
    public String getCountry(){ return country; }
    public Bundle getParams(){ return params; }
}
