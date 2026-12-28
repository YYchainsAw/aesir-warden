// Win32 speech primitives. No files, network, or default microphone input on the recognizer.
#pragma once
#include <sapi.h>
#include <mmsystem.h>
#include <wrl/client.h>
#include <string>
#include <vector>

namespace AliceWindows
{
using Microsoft::WRL::ComPtr;
using FAudio = std::vector<short>;
constexpr unsigned Rate = 16000;
inline WAVEFORMATEX Format() { return {WAVE_FORMAT_PCM, 1, Rate, Rate*2, 2, 16, 0}; }

struct FMicrophone
{
	HWAVEIN Input = nullptr;
	WAVEHDR Buffer{};
	FAudio Samples;
	FMicrophone() = default;
	FMicrophone(const FMicrophone&) = delete;
	FMicrophone& operator=(const FMicrophone&) = delete;
	~FMicrophone() { Close(); }

	bool Open()
	{
		auto Fmt = Format();
		if (Input || waveInOpen(&Input, WAVE_MAPPER, &Fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) return false;
		Samples.resize(12 * Rate);
		Buffer.lpData = reinterpret_cast<char*>(Samples.data());
		Buffer.dwBufferLength = static_cast<DWORD>(Samples.size() * 2);
		if (waveInPrepareHeader(Input, &Buffer, sizeof(Buffer)) == MMSYSERR_NOERROR &&
			waveInAddBuffer(Input, &Buffer, sizeof(Buffer)) == MMSYSERR_NOERROR &&
			waveInStart(Input) == MMSYSERR_NOERROR) return true;
		Close();
		return false;
	}
	void Close()
	{
		if (!Input) return;
		waveInReset(Input);
		waveInUnprepareHeader(Input, &Buffer, sizeof(Buffer));
		waveInClose(Input);
		Input = nullptr;
		Samples.resize(Buffer.dwBytesRecorded / 2);
	}
};

struct FApartment
{
	HRESULT Init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	~FApartment() { if (SUCCEEDED(Init)) CoUninitialize(); }
	bool Ready() const { return SUCCEEDED(Init) || Init == RPC_E_CHANGED_MODE; }
};

inline ComPtr<ISpObjectToken> ChineseToken(bool Voice)
{
	ComPtr<ISpObjectTokenCategory> Category;
	if (FAILED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Category))) ||
		FAILED(Category->SetId(Voice ? SPCAT_VOICES : SPCAT_RECOGNIZERS, FALSE))) return {};
	ComPtr<IEnumSpObjectTokens> Options;
	if (FAILED(Category->EnumTokens(L"Language=804", Voice ? L"Gender=Female" : nullptr, &Options))) return {};
	ComPtr<ISpObjectToken> Token;
	if (Options->Next(1, &Token, nullptr) != S_OK) return {};
	return Token;
}

inline bool AudioStream(ComPtr<IStream>& Bytes, ComPtr<ISpStream>& Stream)
{
	auto Fmt = Format();
	return SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &Bytes)) &&
		SUCCEEDED(CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Stream))) &&
		SUCCEEDED(Stream->SetBaseStream(Bytes.Get(), SPDFID_WaveFormatEx, &Fmt));
}

#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
// Produce in-memory test input only.
inline FAudio Synthesize(const wchar_t* Text)
{
	FApartment Com;
	if (!Com.Ready()) return {};
	auto Token = ChineseToken(true);
	ComPtr<IStream> Bytes;
	ComPtr<ISpStream> Stream;
	ComPtr<ISpVoice> Voice;
	if (!Token || !AudioStream(Bytes, Stream) || FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Voice))) ||
		FAILED(Voice->SetVoice(Token.Get())) || FAILED(Voice->SetOutput(Stream.Get(), FALSE)) ||
		FAILED(Voice->Speak(Text, SPF_IS_NOT_XML, nullptr))) return {};
	STATSTG Stat{};
	if (FAILED(Bytes->Stat(&Stat, STATFLAG_NONAME)) || Stat.cbSize.QuadPart > Rate * 2 * 90 ||
		FAILED(Bytes->Seek({}, STREAM_SEEK_SET, nullptr))) return {};
	FAudio Audio(Stat.cbSize.LowPart / 2);
	ULONG Read = 0;
	if (Audio.empty() || Bytes->Read(Audio.data(), Stat.cbSize.LowPart & ~1UL, &Read) != S_OK) return {};
	return Audio;
}

#endif

enum class EResult { Success, Missing, Unclear, Failed };
struct FTranscript
{
	EResult Result = EResult::Failed;
	std::wstring Text;
};

inline bool HasSignal(const FAudio& Audio, short Threshold)
{
	size_t Audible = 0;
	for (short Value : Audio)
		if ((Value > Threshold || Value < -Threshold) && ++Audible >= Rate / 100) return true;
	return false;
}

inline FTranscript Recognize(FAudio Audio, const std::vector<std::wstring>& Commands)
{
	if (Audio.size() < Rate / 5 || Audio.size() > Rate * 12 || !HasSignal(Audio, 300))
		return {EResult::Unclear, {}};
	FApartment Com;
	if (!Com.Ready()) return {};
	auto Token = ChineseToken(false);
	if (!Token) return {EResult::Missing, {}};
	ComPtr<IStream> Bytes;
	ComPtr<ISpStream> Stream;
	ComPtr<ISpRecognizer> Recognizer;
	ComPtr<ISpRecoContext> Context;
	ComPtr<ISpRecoGrammar> Grammar, Background;
	Audio.resize(Audio.size() + Rate); // flush the final syllable before end-of-stream
	if (!AudioStream(Bytes, Stream) || FAILED(Bytes->Write(Audio.data(), static_cast<ULONG>(Audio.size()*2), nullptr)) ||
		FAILED(Bytes->Seek({}, STREAM_SEEK_SET, nullptr)) ||
		FAILED(CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&Recognizer))) ||
		FAILED(Recognizer->SetRecognizer(Token.Get())) ||
		FAILED(Recognizer->SetRecoState(SPRST_INACTIVE)) ||
		FAILED(Recognizer->SetInput(Stream.Get(), TRUE)) ||
		FAILED(Recognizer->CreateRecoContext(&Context)) || FAILED(Context->SetNotifyWin32Event())) return {};
	const ULONGLONG Mask = SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_END_SR_STREAM) | SPFEI(SPEI_FALSE_RECOGNITION);
	if (FAILED(Context->SetInterest(Mask, Mask)) || FAILED(Context->CreateGrammar(1, &Grammar))) return {};
	if (Commands.empty())
	{
		if (FAILED(Grammar->LoadDictation(nullptr, SPLO_STATIC)) ||
			FAILED(Grammar->SetDictationState(SPRS_ACTIVE))) return {EResult::Missing, {}};
	}
	else
	{
		if (FAILED(Context->CreateGrammar(2, &Background)) || FAILED(Background->LoadDictation(nullptr, SPLO_STATIC)) ||
			FAILED(Background->SetDictationState(SPRS_ACTIVE))) return {};
		SPSTATEHANDLE Root = nullptr;
		if (FAILED(Grammar->ResetGrammar(0x804)) ||
			FAILED(Grammar->GetRule(L"Alice", 1, SPRAF_TopLevel | SPRAF_Active | SPRAF_Dynamic, TRUE, &Root))) return {};
		for (const auto& Command : Commands)
		{
			std::wstring Spaced;
			for (const auto C : Command) { if (!Spaced.empty()) Spaced += L" "; Spaced += C; }
			if (FAILED(Grammar->AddWordTransition(Root, nullptr, Spaced.c_str(), L" ", SPWT_LEXICAL, 1.0f, nullptr))) return {};
		}
		if (FAILED(Grammar->Commit(0)) || FAILED(Grammar->SetRuleIdState(1, SPRS_ACTIVE))) return {};
	}
	if (FAILED(Recognizer->SetRecoState(SPRST_ACTIVE_ALWAYS))) return {};
	const ULONGLONG Deadline = GetTickCount64() + 8000;
	FTranscript Out{EResult::Unclear, {}};
	bool Rejected = false;
	while (GetTickCount64() < Deadline)
	{
		if (Context->WaitForNotifyEvent(100) != S_OK) continue;
		SPEVENT Event{};
		while (Context->GetEvents(1, &Event, nullptr) == S_OK)
		{
			if (Event.eEventId == SPEI_FALSE_RECOGNITION) Rejected = true;
			if (Event.eEventId == SPEI_RECOGNITION && Event.lParam)
			{
				auto* Result = reinterpret_cast<ISpRecoResult*>(Event.lParam);
				wchar_t* Text = nullptr;
				if (SUCCEEDED(Result->GetText(0, SP_GETWHOLEPHRASE, TRUE, &Text, nullptr)) && Text)
				{
					if (!Commands.empty())
					{
						SPPHRASE* Phrase = nullptr;
						if (!Out.Text.empty() || FAILED(Result->GetPhrase(&Phrase)) || !Phrase || Phrase->ullGrammarID != 1 || Phrase->Rule.Confidence < 0)
							Rejected = true;
						CoTaskMemFree(Phrase);
					}
					Out.Text += Text;
					CoTaskMemFree(Text);
				}
			}
			if (Event.elParamType == SPET_LPARAM_IS_OBJECT && Event.lParam)
				reinterpret_cast<IUnknown*>(Event.lParam)->Release();
			if (Event.eEventId == SPEI_END_SR_STREAM)
			{
				if (!Out.Text.empty() && !Rejected) Out.Result = EResult::Success;
				return Out;
			}
		}
	}
	return {};
}
}
