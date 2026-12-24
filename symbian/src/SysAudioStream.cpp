/*
 * SysAudioStream.cpp - see SysAudioStream.h.
 * CSymbianAudioStream is based on DirectAudioStream.cpp by JigokuMaster; the changes:
 *  - KErrUnderflow from MaoscPlayComplete is not an error (the next WriteL restarts the stream; before, one
 *    underflow, e.g. while the menu was open, switched the sound off for good)
 *  - local variables no longer shadow iError, an unsupported rate fails the open instead of playing at 22050
 */
#include "SysAudioStream.h"

static const TInt KWriteBytes = 8192;      // size of the copy buffer; longer writes are split

CSymbianAudioStream* CSymbianAudioStream::NewL(TInt aSampleRate, TInt aBufferSize)
{
    CSymbianAudioStream* self = new (ELeave) CSymbianAudioStream(aSampleRate, aBufferSize);
    CleanupStack::PushL(self);
    self->ConstructL();
    CleanupStack::Pop(self);
    return self;
}

CSymbianAudioStream::CSymbianAudioStream(TInt aSampleRate, TInt aBufferSize)
    : iSampleRate(aSampleRate), iBufferSize(aBufferSize)
{
}

CSymbianAudioStream::~CSymbianAudioStream()
{
    if (iStream)
    {
        iStream->Stop();
        delete iStream;
        iStream = NULL;
    }
    iBuffer.Close();
}

void CSymbianAudioStream::ConstructL()
{
    iError = KErrNone;
    iVolume = 3;

    if (iBufferSize > 0)
    {
        iBuffer.CreateL(iBufferSize);
        iBuffer.SetMax();
        iBuffer.FillZ();
    }

    iStream = CMdaAudioOutputStream::NewL(*this);
    iSettings.Query();
    iSettings.iCaps = TMdaAudioDataSettings::ERealTime | TMdaAudioDataSettings::ESampleRateFixed;
    iSettings.iSampleRate = TMdaAudioDataSettings::ESampleRate22050Hz;
    iSettings.iChannels = TMdaAudioDataSettings::EChannelsStereo;
    iSettings.iFlags = TMdaAudioDataSettings::ENoNetworkRouting;
    iSettings.iVolume = iSettings.iMaxVolume / 2;
    iStream->Open(&iSettings);
    CActiveScheduler::Start();             // wait for MaoscOpenComplete
    User::LeaveIfError(iError);
    if (!iIsOpen)
        User::Leave(KErrNotSupported);
}

TBool CSymbianAudioStream::WriteData(const TUint8* aData, TInt aLen)
{
    if (iError != KErrNone || !iIsOpen)
        return EFalse;
    if (aLen > iBuffer.MaxLength())
        aLen = iBuffer.MaxLength();
    iBuffer.Copy(aData, aLen);

    TInt err = KErrNone;
    TRAP(err, iStream->WriteL(iBuffer));
    if (err != KErrNone)
    {
        iError = err;
        return EFalse;
    }
    CActiveScheduler::Start();             // wait for MaoscBufferCopied
    return iError == KErrNone;
}

void CSymbianAudioStream::SetVolume(TInt aNewVolume)
{
    if (iStream)
    {
        if (aNewVolume < 0) aNewVolume = 0;
        iVolume = (aNewVolume > 10) ? 10 : aNewVolume;
        iStream->SetVolume((iStream->MaxVolume() * iVolume) / 10);
    }
}

TBool CSymbianAudioStream::UpdateSndRate()
{
    TInt rate;
    switch (iSampleRate)
    {
        case 8000:  rate = TMdaAudioDataSettings::ESampleRate8000Hz;  break;
        case 11025: rate = TMdaAudioDataSettings::ESampleRate11025Hz; break;
        case 16000: rate = TMdaAudioDataSettings::ESampleRate16000Hz; break;
        case 22050: rate = TMdaAudioDataSettings::ESampleRate22050Hz; break;
        case 32000: rate = TMdaAudioDataSettings::ESampleRate32000Hz; break;
        case 44100: rate = TMdaAudioDataSettings::ESampleRate44100Hz; break;
        default:    return EFalse;
    }

    TInt err = KErrNone;
    TRAP(err, iStream->SetDataTypeL(KMMFFourCCCodePCM16));
    if (err != KErrNone)
        return EFalse;
    TRAP(err, iStream->SetAudioPropertiesL(rate, TMdaAudioDataSettings::EChannelsStereo));
    return err == KErrNone;
}

// MMdaAudioOutputStreamCallback
void CSymbianAudioStream::MaoscOpenComplete(TInt aError)
{
    iError = aError;
    if (aError == KErrNone)
    {
        iStream->SetPriority(EPriorityMuchMore, EMdaPriorityPreferenceTimeAndQuality);
        iStream->SetVolume((iStream->MaxVolume() * iVolume) / 10);
        iIsOpen = UpdateSndRate();
    }
    CActiveScheduler::Stop();
}

void CSymbianAudioStream::MaoscBufferCopied(TInt aError, const TDesC8& /*aBuffer*/)
{
    iError = aError;
    CActiveScheduler::Stop();
}

void CSymbianAudioStream::MaoscPlayComplete(TInt aError)
{
    // KErrUnderflow just means we were late with the next buffer: not fatal, the next WriteL plays on
    if (aError != KErrNone && aError != KErrUnderflow)
        iError = aError;
}

// ---------------------------------------------------------------- C API
static CSymbianAudioStream* gStream = NULL;

extern "C" int SysAudio_Init(int rate, int channels)
{
    if (gStream)
        SysAudio_Quit();
    if (channels != 2)
        return KErrNotSupported;

    CSymbianAudioStream* s = NULL;
    TRAPD(err, s = CSymbianAudioStream::NewL(rate, KWriteBytes));
    if (err != KErrNone)
        return err;
    gStream = s;
    return 0;
}

extern "C" void SysAudio_Quit(void)
{
    delete gStream;
    gStream = NULL;
}

extern "C" void SysAudio_SetVolume(int volume)
{
    if (gStream)
        gStream->SetVolume(volume);
}

extern "C" int SysAudio_Write(const short* samples, int count)
{
    if (!gStream)
        return 0;
    const TUint8* p = reinterpret_cast<const TUint8*>(samples);
    TInt bytes = count * 2;
    while (bytes > 0)
    {
        TInt n = (bytes > KWriteBytes) ? KWriteBytes : bytes;
        if (!gStream->WriteData(p, n))
            return 0;
        p += n;
        bytes -= n;
    }
    return 1;
}
