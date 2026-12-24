/*
 * SysAudioStream.h - audio output through CMdaAudioOutputStream, "system queue" style:
 * every write is a WriteL() followed by a wait for MaoscBufferCopied, so the call blocks until the
 * device has taken the data. No ring buffer, no helper player, no audio thread.
 * CSymbianAudioStream is the class from DirectAudioStream.cpp (JigokuMaster's), with the error handling
 * tightened. Do not link it together with DirectAudioStream.cpp: both define that class.
 */
#ifndef SYS_AUDIO_STREAM_H
#define SYS_AUDIO_STREAM_H

#ifdef __cplusplus
#include <e32base.h>
#include <mdaaudiooutputstream.h>
#include <mda/common/audio.h>

class CSymbianAudioStream : public CBase, public MMdaAudioOutputStreamCallback
{
public:
    static CSymbianAudioStream* NewL(TInt aSampleRate, TInt aBufferSize);
    ~CSymbianAudioStream();
    TBool WriteData(const TUint8* aData, TInt aLen);   // copies into iBuffer (aLen <= aBufferSize), blocks until copied
    TBool UpdateSndRate();
    void SetVolume(TInt aNewVolume);                    // 0..10

    // from MMdaAudioOutputStreamCallback
    virtual void MaoscOpenComplete(TInt aError);
    virtual void MaoscBufferCopied(TInt aError, const TDesC8& aBuffer);
    virtual void MaoscPlayComplete(TInt aError);

private:
    CSymbianAudioStream(TInt aSampleRate, TInt aBufferSize);
    void ConstructL();
    TBool                   iIsOpen;
    TInt                    iSampleRate;
    CMdaAudioOutputStream*  iStream;
    TMdaAudioDataSettings   iSettings;
    TInt                    iVolume;
    TInt                    iError;
    RBuf8                   iBuffer;
    TInt                    iBufferSize;
};

extern "C" {
#endif

/* Opens the stream. rate: 8000, 11025, 16000, 22050, 32000 or 44100; channels must be 2 (stereo).
 * Returns 0 on success, a Symbian error code otherwise. Needs a running active scheduler (any S60 app). */
int  SysAudio_Init(int rate, int channels);

/* Closes the stream (also fine if it was never opened). */
void SysAudio_Quit(void);

/* 0..10 */
void SysAudio_SetVolume(int volume);

/* Plays 'count' interleaved 16 bit samples (frames * 2) and returns when the device has taken them.
 * Returns 1 on success, 0 if the stream died (phone call, headset removed...): the caller should stop using it. */
int  SysAudio_Write(const short* samples, int count);

#ifdef __cplusplus
}
#endif

#endif
