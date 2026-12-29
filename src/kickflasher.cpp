#include "kickflasher.h"

using namespace daisy;

namespace kickflasher
{
namespace
{
constexpr uint32_t kSidechainMagicAddr = 0x30007F00u;
constexpr uint32_t kSidechainBufAddr   = 0x30007F04u;
constexpr uint32_t kSidechainMagic     = 0x4B463353u; // KF3S
constexpr size_t   kSidechainMax       = 48;

// Under 2 s in all: some firmware has its own 2 s shortcut to the chip's
// bootloader, which cannot store firmware for this one.
constexpr float    kUpdateHoldMs = 1500.f;
constexpr uint32_t kUpdateWaitMs = 400;

bool InInterrupt()
{
    return __get_IPSR() != 0;
}

bool HasBootloader()
{
    return System::GetProgramMemoryRegion()
           != System::MemoryRegion::INTERNAL_FLASH;
}

// ADC3 writes IN 3 here at the audio rate, about 5 ms. The section name keeps
// this after libDaisy's own .sram1_bss buffers, whose addresses emu/ relies on.
constexpr size_t kSidechainRing = 256; // power of two
uint16_t __attribute__((section(".sram1_bss_sidechain")))
sidechain_ring[kSidechainRing];

ADC_HandleTypeDef sidechain_adc;
DMA_HandleTypeDef sidechain_dma;

float RingSample(size_t index)
{
    return static_cast<float>(sidechain_ring[index & (kSidechainRing - 1)])
               / 32768.f
           - 1.f;
}
}

// The board whose knobs the system tick reads.
Kickflasher* volatile polled_board = nullptr;

Kickflasher* Kickflasher::active_ = nullptr;
daisy::AudioHandle::AudioCallback Kickflasher::user_cb_ = nullptr;
daisy::AudioHandle::InterleavingAudioCallback Kickflasher::user_icb_ = nullptr;

void Kickflasher::Init(bool boost)
{
    seed.Configure();
    seed.Init(boost);
    InitButtons();
    InitFootswitches();
    InitKnobs();
    InitDisplay();
    InitRings();
    InitMidi();
    SetAudioBlockSize(48);
    for(size_t i = 0; i < kSidechainMax; i++)
        sidechain_buf[i] = 0.f;
}

void Kickflasher::DelayMs(size_t del)
{
    ServiceUpdateRequest();
    seed.DelayMs(del);
}

void Kickflasher::SetHidUpdateRates()
{
    sidechain.SetSampleRate(AudioCallbackRate());
}

void Kickflasher::StartAudio(AudioHandle::InterleavingAudioCallback cb)
{
    active_   = this;
    user_icb_ = cb;
    user_cb_  = nullptr;
    seed.StartAudio(AudioHookInterleaved);
}

void Kickflasher::StartAudio(AudioHandle::AudioCallback cb)
{
    active_   = this;
    user_cb_  = cb;
    user_icb_ = nullptr;
    seed.StartAudio(AudioHook);
}

void Kickflasher::ChangeAudioCallback(AudioHandle::InterleavingAudioCallback cb)
{
    active_   = this;
    user_icb_ = cb;
    user_cb_  = nullptr;
    seed.ChangeAudioCallback(AudioHookInterleaved);
}

void Kickflasher::ChangeAudioCallback(AudioHandle::AudioCallback cb)
{
    active_   = this;
    user_cb_  = cb;
    user_icb_ = nullptr;
    seed.ChangeAudioCallback(AudioHook);
}

void Kickflasher::AudioHook(AudioHandle::InputBuffer  in,
                            AudioHandle::OutputBuffer out,
                            size_t                    size)
{
    if(active_)
    {
        active_->CaptureSidechain(size);
        active_->midi_jack.Poll();
    }
    if(user_cb_)
        user_cb_(in, out, size);
}

void Kickflasher::AudioHookInterleaved(AudioHandle::InterleavingInputBuffer  in,
                                       AudioHandle::InterleavingOutputBuffer out,
                                       size_t                                size)
{
    if(active_)
    {
        active_->CaptureSidechain(size / 2);
        active_->midi_jack.Poll();
    }
    if(user_icb_)
        user_icb_(in, out, size);
}

void Kickflasher::CaptureSidechain(size_t size)
{
    if(size > kSidechainMax)
        size = kSidechainMax;

    volatile uint32_t* magic = reinterpret_cast<volatile uint32_t*>(kSidechainMagicAddr);
    if(*magic == kSidechainMagic)
    {
        volatile float* src = reinterpret_cast<volatile float*>(kSidechainBufAddr);
        for(size_t i = 0; i < size; i++)
            sidechain_buf[i] = src[i];
        return;
    }

    if(!sidechain_running_)
    {
        // One reading per block. Only good enough for slow signals.
        sidechain.Process();
        float sample = (sidechain.Value() - 0.5f) * 2.f;
        for(size_t i = 0; i < size; i++)
            sidechain_buf[i] = sample;
        return;
    }

    // The timer and the codec run from different PLLs, so a block brings 48
    // samples give or take one. Stretch what arrived over the block.
    size_t write = (kSidechainRing - __HAL_DMA_GET_COUNTER(&sidechain_dma))
                   & (kSidechainRing - 1);
    if(!sidechain_primed_)
    {
        sidechain_primed_ = true;
        sidechain_read_   = write;
        sidechain_last_   = RingSample(write - 1);
        sidechain_dc_x_   = sidechain_last_;
        sidechain_dc_y_   = 0.f;
    }
    size_t arrived = (write - sidechain_read_) & (kSidechainRing - 1);
    float  step    = static_cast<float>(arrived) / static_cast<float>(size);
    float  dc_coef = 1.f - 6.2831853f * 10.f / AudioSampleRate();
    for(size_t i = 0; i < size; i++)
    {
        // Position 0 is the last sample of the previous block.
        float  pos  = step * static_cast<float>(i + 1);
        size_t n    = static_cast<size_t>(pos);
        float  frac = pos - static_cast<float>(n);
        float  a    = n == 0 ? sidechain_last_ : RingSample(sidechain_read_ + n - 1);
        float  b    = n < arrived ? RingSample(sidechain_read_ + n) : a;
        float  x    = a + (b - a) * frac;

        sidechain_dc_y_  = x - sidechain_dc_x_ + dc_coef * sidechain_dc_y_;
        sidechain_dc_x_  = x;
        sidechain_buf[i] = sidechain_dc_y_;
    }
    if(arrived > 0)
        sidechain_last_ = RingSample(write - 1);
    sidechain_read_ = write;
}

/** Sample IN 3 on ADC3, triggered by TIM15 at the audio rate, into a circular
    DMA buffer. ADC1 oversamples too heavily for audio. libDaisy uses none of ADC3,
    TIM15, and DMA2 stream 7. */
bool Kickflasher::StartSidechainAdc()
{
    __HAL_RCC_ADC3_CLK_ENABLE();
    __HAL_RCC_TIM15_CLK_ENABLE();
    __HAL_RCC_DMA2_CLK_ENABLE();

    sidechain_dma.Instance                 = DMA2_Stream7;
    sidechain_dma.Init.Request             = DMA_REQUEST_ADC3;
    sidechain_dma.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    sidechain_dma.Init.PeriphInc           = DMA_PINC_DISABLE;
    sidechain_dma.Init.MemInc              = DMA_MINC_ENABLE;
    sidechain_dma.Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    sidechain_dma.Init.MemDataAlignment    = DMA_MDATAALIGN_HALFWORD;
    sidechain_dma.Init.Mode                = DMA_CIRCULAR;
    sidechain_dma.Init.Priority            = DMA_PRIORITY_LOW;
    sidechain_dma.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;
    if(HAL_DMA_Init(&sidechain_dma) != HAL_OK)
        return false;

    sidechain_adc.Instance                      = ADC3;
    sidechain_adc.Init.ClockPrescaler           = ADC_CLOCK_ASYNC_DIV2;
    sidechain_adc.Init.Resolution               = ADC_RESOLUTION_16B;
    sidechain_adc.Init.ScanConvMode             = ADC_SCAN_DISABLE;
    sidechain_adc.Init.EOCSelection             = ADC_EOC_SINGLE_CONV;
    sidechain_adc.Init.LowPowerAutoWait         = DISABLE;
    sidechain_adc.Init.ContinuousConvMode       = DISABLE;
    sidechain_adc.Init.NbrOfConversion          = 1;
    sidechain_adc.Init.DiscontinuousConvMode    = DISABLE;
    sidechain_adc.Init.ExternalTrigConv         = ADC_EXTERNALTRIG_T15_TRGO;
    sidechain_adc.Init.ExternalTrigConvEdge     = ADC_EXTERNALTRIGCONVEDGE_RISING;
    sidechain_adc.Init.ConversionDataManagement = ADC_CONVERSIONDATA_DMA_CIRCULAR;
    sidechain_adc.Init.Overrun                  = ADC_OVR_DATA_OVERWRITTEN;
    sidechain_adc.Init.LeftBitShift             = ADC_LEFTBITSHIFT_NONE;
    // Four conversions take about 11 us, which fits a 48 kHz period.
    sidechain_adc.Init.OversamplingMode                   = ENABLE;
    sidechain_adc.Init.Oversampling.Ratio                 = 4;
    sidechain_adc.Init.Oversampling.RightBitShift         = ADC_RIGHTBITSHIFT_2;
    sidechain_adc.Init.Oversampling.TriggeredMode         = ADC_TRIGGEREDMODE_SINGLE_TRIGGER;
    sidechain_adc.Init.Oversampling.OversamplingStopReset = ADC_REGOVERSAMPLING_CONTINUED_MODE;
    if(HAL_ADC_Init(&sidechain_adc) != HAL_OK)
        return false;
    __HAL_LINKDMA(&sidechain_adc, DMA_Handle, sidechain_dma);

    ADC_ChannelConfTypeDef channel = {};
    channel.Channel                = kSidechainAdc3Channel;
    channel.Rank                   = ADC_REGULAR_RANK_1;
    channel.SamplingTime           = ADC_SAMPLETIME_8CYCLES_5;
    channel.SingleDiff             = ADC_SINGLE_ENDED;
    channel.OffsetNumber           = ADC_OFFSET_NONE;
    if(HAL_ADC_ConfigChannel(&sidechain_adc, &channel) != HAL_OK)
        return false;

    // No interrupts are enabled for this stream: the audio callback reads the
    // DMA position itself.
    if(HAL_ADC_Start_DMA(&sidechain_adc,
                         reinterpret_cast<uint32_t*>(sidechain_ring),
                         kSidechainRing)
       != HAL_OK)
        return false;

    TIM15->CR1 = 0;
    TIM15->PSC = 0;
    SetSidechainRate();
    TIM15->CR2 = TIM_CR2_MMS_1; // TRGO on update
    TIM15->EGR = TIM_EGR_UG;
    TIM15->CR1 = TIM_CR1_CEN;
    return true;
}

void Kickflasher::StopSidechainAdc()
{
    if(!sidechain_running_)
        return;
    sidechain_running_ = false;
    TIM15->CR1         = 0;
    HAL_ADC_Stop_DMA(&sidechain_adc);
}

void Kickflasher::SetSidechainRate()
{
    // libDaisy runs APB2 at half the bus clock, and its timers at twice APB2.
    float clock = static_cast<float>(HAL_RCC_GetPCLK2Freq()) * 2.f;
    TIM15->ARR  = static_cast<uint32_t>(clock / AudioSampleRate() + 0.5f) - 1;
}

float Kickflasher::GetSidechain() const
{
    return sidechain_buf[0];
}

float Kickflasher::GetSidechain(size_t index) const
{
    return index < kSidechainMax ? sidechain_buf[index] : 0.f;
}

void Kickflasher::StopAudio()
{
    seed.StopAudio();
}

void Kickflasher::SetAudioBlockSize(size_t size)
{
    seed.SetAudioBlockSize(size);
    SetHidUpdateRates();
}

size_t Kickflasher::AudioBlockSize()
{
    return seed.AudioBlockSize();
}

void Kickflasher::SetAudioSampleRate(SaiHandle::Config::SampleRate samplerate)
{
    seed.SetAudioSampleRate(samplerate);
    SetHidUpdateRates();
    if(sidechain_running_)
        SetSidechainRate();
}

float Kickflasher::AudioSampleRate()
{
    return seed.AudioSampleRate();
}

float Kickflasher::AudioCallbackRate()
{
    return seed.AudioCallbackRate();
}

void Kickflasher::StartAdc()
{
    seed.adc.Start();
    if(!sidechain_running_)
    {
        sidechain_primed_  = false;
        sidechain_running_ = StartSidechainAdc();
    }
}

void Kickflasher::StopAdc()
{
    seed.adc.Stop();
    StopSidechainAdc();
}

void Kickflasher::ProcessAnalogControls()
{
    for(Knob* knob : knobs)
        knob->Process();
    sidechain.Process();
}

float Kickflasher::GetKnobValue(KnobIndex k)
{
    size_t idx = k < KNOB_LAST ? k : KNOB_1;
    return knobs[idx]->Value();
}

void Kickflasher::ProcessDigitalControls()
{
    const uint8_t down = switches.Read();
    for(int i = 0; i < BUTTON_LAST; i++)
        buttons[i]->Debounce((down >> i & 1) != 0);
    for(int i = 0; i < KNOB_LAST; i++)
        knobs[i]->DebouncePress((down >> (4 + i) & 1) != 0);
    footswitch1.Debounce();
    footswitch2.Debounce();
    CheckUpdateShortcut();
}

void Kickflasher::CheckUpdateShortcut()
{
    if(!update_requested_)
    {
        if(footswitch1.TimeHeldMs() < kUpdateHoldMs
           || footswitch2.TimeHeldMs() < kUpdateHoldMs)
            return;
        update_requested_at_ = System::GetNow();
        update_requested_    = true;
    }
    // Controls may be read in the audio callback, where the display must not be
    // touched. The main loop then takes over in DelayMs() or UpdateLeds(). If it
    // does not, it may have hung: restart without the message.
    ServiceUpdateRequest();
    if(HasBootloader() && System::GetNow() - update_requested_at_ >= kUpdateWaitMs)
        System::ResetToBootloader(System::BootloaderMode::DAISY_INFINITE_TIMEOUT);
}

void Kickflasher::ServiceUpdateRequest()
{
    if(update_requested_ && !InInterrupt())
        EnterUpdateMode();
}

void Kickflasher::EnterUpdateMode()
{
    StopAudio();
    rings.Clear();
    rings.Show();

    const Color565 bg = Rgb565(8, 10, 12);
    const Color565 fg = Rgb565(230, 230, 220);
    display.Fill(bg);
    display.WriteString(12, 10, "UPDATE MODE", Font_11x18, Rgb565(232, 156, 48), bg);
    display.WriteString(12, 40, "Send new firmware over USB.", Font_7x10, fg, bg);
    display.WriteString(12, 56, "Unplug the power to cancel.", Font_7x10, fg, bg);
    display.Update();

    // Without the Daisy bootloader, use the one in the chip.
    System::ResetToBootloader(HasBootloader()
                                  ? System::BootloaderMode::DAISY_INFINITE_TIMEOUT
                                  : System::BootloaderMode::STM);
    while(1) {}
}

void Kickflasher::ClearLeds()
{
    rings.Clear();
}

void Kickflasher::UpdateLeds()
{
    ServiceUpdateRequest();
    rings.Show();
}

void Kickflasher::SetRing(Ring ring, uint8_t r, uint8_t g, uint8_t b)
{
    rings.SetRing(static_cast<int>(ring), r, g, b);
}

void Kickflasher::InitButtons()
{
    switches.Init(pin_switches_load, pin_switches_clock, pin_switches_data);

    buttons[BUTTON_1] = &button1;
    buttons[BUTTON_2] = &button2;
    buttons[BUTTON_3] = &button3;
    buttons[BUTTON_4] = &button4;
}

void Kickflasher::InitFootswitches()
{
    footswitch1.Init(pin_footswitch_1);
    footswitch2.Init(pin_footswitch_2);

    footswitches[FOOTSWITCH_1] = &footswitch1;
    footswitches[FOOTSWITCH_2] = &footswitch2;
}

// The browser emulator finds the knobs of any firmware by this name.
static volatile struct
{
    char                     name[8];
    volatile Knob::Emulated* knob[Kickflasher::KNOB_LAST];
} emulator_knobs;

void Kickflasher::InitKnobs()
{
    AdcChannelConfig adc_init;
    adc_init.InitSingle(pin_sidechain);
    seed.adc.Init(&adc_init, 1);
    sidechain.Init(seed.adc.GetPtr(0), seed.AudioCallbackRate());

    knob1.Init(pin_knob_1a, pin_knob_1b);
    knob2.Init(pin_knob_2a, pin_knob_2b);
    knob3.Init(pin_knob_3a, pin_knob_3b);
    knob4.Init(pin_knob_4a, pin_knob_4b);

    knobs[KNOB_1] = &knob1;
    knobs[KNOB_2] = &knob2;
    knobs[KNOB_3] = &knob3;
    knobs[KNOB_4] = &knob4;
    polled_board  = this;

    for(int i = 0; i < KNOB_LAST; i++)
        emulator_knobs.knob[i] = knobs[i]->GetEmulated();
    static const char name[] = "KFKNOBS2";
    for(int i = 0; i < 8; i++)
        emulator_knobs.name[i] = name[i];
}

void Kickflasher::InitDisplay()
{
    display.Init();
}

void Kickflasher::InitRings()
{
    rings.Init();
    ClearLeds();
    UpdateLeds();
}

void Kickflasher::InitMidi()
{
    MidiUsbHandler::Config midi_config;
    midi_config.transport_config.periph = MidiUsbTransport::Config::INTERNAL;
    midi.Init(midi_config);
    midi.StartReceive();
    midi_jack.Init();
}

} // namespace kickflasher

// The HAL calls this every millisecond.
extern "C" void HAL_SYSTICK_Callback(void)
{
    if(kickflasher::polled_board)
        for(kickflasher::Knob* knob : kickflasher::polled_board->knobs)
            knob->Poll();
}
