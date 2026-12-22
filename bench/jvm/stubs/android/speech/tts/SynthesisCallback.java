package android.speech.tts;
public interface SynthesisCallback {
    int getMaxBufferSize();
    int start(int sampleRateInHz, int audioFormat, int channelCount);
    int audioAvailable(byte[] buffer, int offset, int length);
    void done();
    void error();
}
