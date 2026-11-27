/*
 *  cam_altair.cpp
 *  PHD Guiding
 *
 *  Created by Robin Glover.
 *  Copyright (c) 2014 Robin Glover
 *  Copyright (c) 2018 Andy Galasso
 *  All rights reserved.
 *
 *  This source code is distributed under the following "BSD" license
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions are met:
 *    Redistributions of source code must retain the above copyright notice,
 *     this list of conditions and the following disclaimer.
 *    Redistributions in binary form must reproduce the above copyright notice,
 *     this list of conditions and the following disclaimer in the
 *     documentation and/or other materials provided with the distribution.
 *    Neither the name of openphdguiding.org nor the names of its
 *     contributors may be used to endorse or promote products derived from
 *     this software without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 *  AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 *  IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 *  ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE
 *  LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 *  CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 *  SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 *  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 *  CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 *  ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 *  POSSIBILITY OF SUCH DAMAGE.
 *
 */

#include "phd.h"

#ifdef ALTAIR

# include "cam_altair.h"
# include "altaircam.h"
# include "image_math.h"

# ifdef __WINDOWS__

struct SDKLib
{
    HMODULE m_module;

#  define SDK(f) decltype(Altaircam_##f) *f;
#  define SDK_OPT(f) SDK(f)
#  include "altaircam_sdk.h"
#  undef SDK
#  undef SDK_OPT

    SDKLib() : m_module(nullptr) { }
    ~SDKLib() { Unload(); }

    bool _Load(LPCTSTR filename, const char *prefix)
    {
        if (m_module)
            return true;

        Debug.Write(wxString::Format("Altair: loading %s\n", filename));

        m_module = LoadLibrary(filename);
        if (!m_module)
        {
            Debug.Write(wxString::Format("Altair: could not load library %s\n", filename));
            return false;
        }

        try
        {
#  define _GPA(f)                                                                                                              \
      std::ostringstream os;                                                                                                   \
      os << prefix << #f;                                                                                                      \
      std::string name = os.str();                                                                                             \
      f = reinterpret_cast<decltype(Altaircam_##f) *>(GetProcAddress(m_module, name.c_str()))
#  define SDK(f)                                                                                                               \
      do                                                                                                                       \
      {                                                                                                                        \
          _GPA(f);                                                                                                             \
          if (!f)                                                                                                              \
              throw name;                                                                                                      \
      } while (false);
#  define SDK_OPT(f)                                                                                                           \
      do                                                                                                                       \
      {                                                                                                                        \
          _GPA(f);                                                                                                             \
      } while (false);
#  include "altaircam_sdk.h"
#  undef SDK
#  undef SDK_OPT
#  undef _GPA
        }
        catch (const std::string& name)
        {
            Debug.Write(wxString::Format("Altair: %s missing symbol %s\n", filename, name.c_str()));
            Unload();
            return false;
        }

        Debug.Write(wxString::Format("Altair: SDK version %s\n", Version()));

        return true;
    }

    bool Load() { return _Load(_T("altaircam.dll"), "Altaircam_"); }

    bool LoadLegacy() { return _Load(_T("AltairCam_legacy.dll"), "Toupcam_"); }

    void Unload()
    {
        if (m_module)
        {
            FreeLibrary(m_module);
            m_module = nullptr;
        }
    }
};

# endif // __WINDOWS__

struct AltairCamera : public GuideCamera
{
    enum
    {
        MAX_DISCARD_FRAMES = 5
    };

    AltairCamType m_type;
    SDKLib m_sdk;
    wxRect m_frame;
    unsigned char *m_buffer;
    bool m_isColor;
    bool m_capturing;
    unsigned int m_discardCnt;
    int m_minGain;
    int m_maxGain;
    double m_devicePixelSize;
    HAltaircam m_handle;
    volatile bool m_frameReady;
    bool m_reduceResolution;
    unsigned int m_framesToDiscard;

    AltairCamera(AltairCamType type);
    ~AltairCamera();

    bool LoadSDK();

    bool CanSelectCamera() const override { return true; }
    bool EnumCameras(wxArrayString& names, wxArrayString& ids) override;
    bool Capture(int duration, usImage& img, int options, const wxRect& subframe) override;
    bool Connect(const wxString& camId) override;
    bool Disconnect() override;

    bool ST4PulseGuideScope(int direction, int duration) override;

    void ShowPropertyDialog() override;

    bool HasNonGuiCapture() override { return true; }
    bool ST4HasNonGuiMove() override { return true; }
    wxByte BitsPerPixel() override;
    bool GetDevicePixelSize(double *devPixelSize) override;

    void StopCapture();
};

class AltairCameraDlg : public wxDialog
{
public:
    wxCheckBox *m_reduceRes;
    wxSpinCtrl *m_framesToDiscard;

    AltairCameraDlg(wxWindow *parent);
    ~AltairCameraDlg() { }
};

AltairCameraDlg::AltairCameraDlg(wxWindow *parent)
    : wxDialog(parent, wxID_ANY, _("Altair Camera Settings"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE)
{
    SetSizeHints(wxDefaultSize, wxDefaultSize);

    wxBoxSizer *top_sizer = new wxBoxSizer(wxVERTICAL);

    wxStaticBoxSizer *sbSizer3 = new wxStaticBoxSizer(new wxStaticBox(this, wxID_ANY, _("Settings")), wxVERTICAL);

    wxBoxSizer *sizer1 = new wxBoxSizer(wxHORIZONTAL);
    m_reduceRes = new wxCheckBox(this, wxID_ANY, wxString::Format(_("Reduced Resolution (by ~%d%%)"), 20), wxDefaultPosition,
                                 wxDefaultSize, 0);
    sizer1->Add(m_reduceRes, 0, wxALL, 5);
    sbSizer3->Add(sizer1);

    wxBoxSizer *sizer2 = new wxBoxSizer(wxHORIZONTAL);
    wxStaticText *txt1 = new wxStaticText(this, wxID_ANY, _("Discard Frames"));
    sizer2->Add(txt1, 0, wxALL, 5);
    int width = StringWidth(this, _T("00"));
    m_framesToDiscard = pFrame->MakeSpinCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(width, -1),
                                             wxSP_ARROW_KEYS, 0, AltairCamera::MAX_DISCARD_FRAMES, 0);
    m_framesToDiscard->SetToolTip(
        _("Discard this many frames when capturing starts. "
          "Useful for preventing initial under-exposed frames interfering with automatic star selection."));
    sizer2->Add(m_framesToDiscard, 0, wxALL, 5);
    sbSizer3->Add(sizer2);

    top_sizer->Add(sbSizer3, 1, wxEXPAND, 5);

    wxStdDialogButtonSizer *sdbSizer2 = new wxStdDialogButtonSizer();
    wxButton *sdbSizer2OK = new wxButton(this, wxID_OK);
    wxButton *sdbSizer2Cancel = new wxButton(this, wxID_CANCEL);
    sdbSizer2->AddButton(sdbSizer2OK);
    sdbSizer2->AddButton(sdbSizer2Cancel);
    sdbSizer2->Realize();

    top_sizer->Add(sdbSizer2, 0, wxALL | wxEXPAND, 5);

    SetSizer(top_sizer);
    Layout();
    Fit();

    Centre(wxBOTH);
}

static int GetConfigDiscardFrames()
{
    int n = pConfig->Profile.GetInt("/camera/Altair/DiscardFrames", 0);
    return wxMax(0, wxMin((int) AltairCamera::MAX_DISCARD_FRAMES, n));
}

AltairCamera::AltairCamera(AltairCamType type) : m_type(type), m_buffer(nullptr), m_capturing(false)
{
    Name = _T("Altair Camera");
    Connected = false;
    m_hasGuideOutput = true;
    HasSubframes = false;
    HasGainControl = true; // workaround: ok to set to false later, but brain dialog will crash if we start false then change to
                           // true later when the camera is connected
    PropertyDialogType = PROPDLG_WHEN_DISCONNECTED;

    this->m_framesToDiscard = GetConfigDiscardFrames();
}

AltairCamera::~AltairCamera()
{
    delete[] m_buffer;
}

wxByte AltairCamera::BitsPerPixel()
{
    return 8;
}

inline static int cam_gain(int minval, int maxval, int pct)
{
    return minval + pct * (maxval - minval) / 100;
}

inline static int gain_pct(int minval, int maxval, int val)
{
    return (val - minval) * 100 / (maxval - minval);
}

static unsigned int Enum(const SDKLib& sdk, AltaircamDeviceV2 inst[ALTAIRCAM_MAX])
{
    if (sdk.EnumV2)
        return sdk.EnumV2(inst);

    static AltaircamModelV2 s_model[ALTAIRCAM_MAX];
    static AltaircamDevice s_inst1[ALTAIRCAM_MAX];

    unsigned int count = sdk.Enum(s_inst1);
    for (unsigned int i = 0; i < count; i++)
    {
        memcpy(&inst[i].displayname[0], &s_inst1[i].displayname[0], sizeof(inst[i].displayname));
        memcpy(&inst[i].id[0], &s_inst1[i].id[0], sizeof(inst[i].id));
        s_model[i].name = s_inst1[i].model->name;
        s_model[i].flag = s_inst1[i].model->flag;
        s_model[i].maxspeed = s_inst1[i].model->maxspeed;
        s_model[i].preview = s_inst1[i].model->preview;
        s_model[i].still = 0; // unknown
        s_model[i].maxfanspeed = 0; // unknown
        s_model[i].ioctrol = 0;
        s_model[i].xpixsz = 0.f;
        s_model[i].ypixsz = 0.f;
        memcpy(&s_model[i].res[0], &s_inst1[i].model->res[0], sizeof(s_model[i].res));
        inst[i].model = &s_model[i];
    }

    return count;
}

bool AltairCamera::LoadSDK()
{
    switch (m_type)
    {
    default:
    case ALTAIR_CAM_CURRENT:
        return m_sdk.Load();

    case ALTAIR_CAM_LEGACY:
        return m_sdk.LoadLegacy();
    }
}

bool AltairCamera::EnumCameras(wxArrayString& names, wxArrayString& ids)
{
    if (!LoadSDK())
        return true;

    AltaircamDeviceV2 ai[ALTAIRCAM_MAX];
    unsigned numCameras = Enum(m_sdk, ai);

    for (int i = 0; i < numCameras; i++)
    {
        names.Add(ai[i].displayname);
        ids.Add(ai[i].id);
    }

    return false;
}

bool AltairCamera::Connect(const wxString& camIdArg)
{
    if (!LoadSDK())
        return true;

    AltaircamDeviceV2 ainst[ALTAIRCAM_MAX];
    unsigned int numCameras = Enum(m_sdk, ainst);

    if (numCameras == 0)
    {
        return CamConnectFailed(_("No Altair cameras detected"));
    }

    wxString camId(camIdArg);
    if (camId == DEFAULT_CAMERA_ID)
        camId = ainst[0].id;

    const AltaircamDeviceV2 *pai = nullptr;
    for (unsigned int i = 0; i < numCameras; i++)
    {
        if (camId == ainst[i].id)
        {
            pai = &ainst[i];
            break;
        }
    }
    if (!pai)
    {
        return CamConnectFailed(_("Specified Altair Camera not found."));
    }

    m_handle = m_sdk.Open(camId);
    if (!m_handle)
    {
        return CamConnectFailed(_("Failed to open Altair Camera."));
    }

    Connected = true;

    Name = pai->displayname;
    bool hasROI = (pai->model->flag & ALTAIRCAM_FLAG_ROI_HARDWARE) != 0;
    bool hasSkip = (pai->model->flag & ALTAIRCAM_FLAG_BINSKIP_SUPPORTED) != 0;
    m_isColor = (pai->model->flag & ALTAIRCAM_FLAG_MONO) == 0;

    Debug.Write(wxString::Format("ALTAIR: isColor = %d, hasROI = %d, hasSkip = %d\n", m_isColor, hasROI, hasSkip));

    int width, height;
    if (FAILED(m_sdk.get_Resolution(m_handle, 0, &width, &height)))
    {
        Disconnect();
        return CamConnectFailed(_("Failed to get camera resolution for Altair Camera."));
    }
    wxSize fullFrameSize(width, height);

    delete[] m_buffer;
    // new SDK has issues with some ROI functions needing full resolution buffer size
    m_buffer = new unsigned char[fullFrameSize.x * fullFrameSize.y];

    m_reduceResolution = pConfig->Profile.GetBoolean("/camera/Altair/ReduceResolution", false);
    FrameSize = fullFrameSize;
    if (hasROI && m_reduceResolution)
    {
        FrameSize.Scale(0.8, 0.8);
    }

    float xSize, ySize;
    m_devicePixelSize = 3.75; // for all cameras so far....
    if (m_sdk.get_PixelSize(m_handle, 0, &xSize, &ySize) == 0)
    {
        m_devicePixelSize = xSize;
    }

    HasGainControl = false;

    unsigned short min, max, def;
    if (SUCCEEDED(m_sdk.get_ExpoAGainRange(m_handle, &min, &max, &def)))
    {
        m_minGain = min;
        m_maxGain = max;
        HasGainControl = max > min;
    }

    m_sdk.put_Speed(m_handle, 0);
    m_sdk.put_RealTime(m_handle, TRUE);

    if (hasSkip)
        m_sdk.put_Mode(m_handle, 0);

    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_RAW, 1);

# if 0
    // TODO: this is the initialization code copied from cam_touptek.cpp
    // I was hoping this one of these might help with the problem of the first
    // frame exposure being very low, but it had no effect. Leaving these
    // disabled for now rather than risk introducing a change that is
    // incompatible with one of the camera models I am unable to test with.
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_PROCESSMODE, 0);
    //m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_BITDEPTH, m_cam.m_bpp == 8 ? 0 : 1);
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_LINEAR, 0);
    //m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_CURVE, 0); // resetting this one fails on all the cameras I have
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_COLORMATIX, 0);
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_WBGAIN, 0);
    //m_sdk.put_Option(ALTAIRCAM_OPTION_TRIGGER, 1);  // software trigger
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_AUTOEXP_POLICY, 0); // 0="Exposure Only" 1="Exposure Preferred"
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_ROTATE, 0);
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_UPSIDE_DOWN, 0);
    //m_cam.SetOption(m_handle, ALTAIRCAM_OPTION_CG, 0); // "Conversion Gain" 0=LCG 1=HCG 2=HDR // setting this fails
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_FFC, 0);
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_DFC, 0);
    m_sdk.put_Option(m_handle, ALTAIRCAM_OPTION_SHARPENING, 0);
# endif

    m_sdk.put_AutoExpoEnable(m_handle, 0);

    m_frame = wxRect(FrameSize);

    Debug.Write(wxString::Format("Altair: frame (%d,%d)+(%d,%d)\n", m_frame.x, m_frame.y, m_frame.width, m_frame.height));

    if (hasROI && m_reduceResolution)
    {
        m_sdk.put_Roi(m_handle, 0, 0, FrameSize.x, FrameSize.y);
    }

    return false;
}

void AltairCamera::StopCapture()
{
    if (m_capturing)
    {
        Debug.AddLine("Altair: stopcapture");
        m_sdk.Stop(m_handle);
        m_capturing = false;
    }
}

bool AltairCamera::GetDevicePixelSize(double *devPixelSize)
{
    if (!Connected)
        return true;

    *devPixelSize = m_devicePixelSize;
    return false; // Pixel size is known in any case
}

void AltairCamera::ShowPropertyDialog()
{
    AltairCameraDlg dlg(wxGetApp().GetTopWindow());

    bool value = pConfig->Profile.GetBoolean("/camera/Altair/ReduceResolution", false);
    dlg.m_reduceRes->SetValue(value);

    int n = GetConfigDiscardFrames();
    dlg.m_framesToDiscard->SetValue(n);

    if (dlg.ShowModal() == wxID_OK)
    {
        m_reduceResolution = dlg.m_reduceRes->GetValue();
        pConfig->Profile.SetBoolean("/camera/Altair/ReduceResolution", m_reduceResolution);

        m_framesToDiscard = dlg.m_framesToDiscard->GetValue();
        pConfig->Profile.SetInt("/camera/Altair/DiscardFrames", m_framesToDiscard);
    }
}

bool AltairCamera::Disconnect()
{
    StopCapture();
    m_sdk.Close(m_handle);

    Connected = false;

    delete[] m_buffer;
    m_buffer = nullptr;

    return false;
}

void __stdcall CameraCallback(unsigned int event, void *pCallbackCtx)
{
    if (event == ALTAIRCAM_EVENT_IMAGE)
    {
        AltairCamera *cam = (AltairCamera *) pCallbackCtx;
        cam->m_frameReady = true;
    }
}

// static void flush_buffered_image(int cameraId, usImage& img)
//{
//     enum { NUM_IMAGE_BUFFERS = 2 }; // camera has 2 internal frame buffers
//
//     // clear buffered frames if any
//
//     for (unsigned int num_cleared = 0; num_cleared < NUM_IMAGE_BUFFERS; num_cleared++)
//     {
//         ASI_ERROR_CODE status = ASIGetVideoData(cameraId, (unsigned char *) img.ImageData, img.NPixels * sizeof(unsigned
//         short), 0); if (status != ASI_SUCCESS)
//             break; // no more buffered frames
//
//         Debug.Write(wxString::Format("Altair: getimagedata clearbuf %u ret %d\n", num_cleared + 1, status));
//     }
// }

bool AltairCamera::Capture(int duration, usImage& img, int options, const wxRect& subframe)
{
    if (img.Init(FrameSize))
    {
        DisconnectWithAlert(CAPT_FAIL_MEMORY);
        return true;
    }

    wxRect frame;
    frame = wxRect(FrameSize);

    long exposureUS = duration * 1000;
    unsigned int cur_exp;
    if (m_sdk.get_ExpoTime(m_handle, &cur_exp) == 0 && cur_exp != exposureUS)
    {
        Debug.Write(wxString::Format("Altair: set CONTROL_EXPOSURE %d\n", exposureUS));
        m_sdk.put_ExpoTime(m_handle, exposureUS);
    }

    long new_gain = cam_gain(m_minGain, m_maxGain, GuideCameraGain);
    unsigned short cur_gain;
    if (m_sdk.get_ExpoAGain(m_handle, &cur_gain) == 0 && new_gain != cur_gain)
    {
        Debug.Write(wxString::Format("Altair: set CONTROL_GAIN %d%% %d\n", GuideCameraGain, new_gain));
        m_sdk.put_ExpoAGain(m_handle, new_gain);
    }

    // the camera and/or driver will buffer frames and return the oldest frame,
    // which could be quite stale. read out all buffered frames so the frame we
    // get is current

    // flush_buffered_image(m_handle, img);
    unsigned int width, height;
    while (SUCCEEDED(m_sdk.PullImage(m_handle, m_buffer, 8, &width, &height)))
    {
    }

    if (!m_capturing)
    {
        Debug.AddLine("Altair: startcapture");
        m_frameReady = false;
        HRESULT result = m_sdk.StartPullModeWithCallback(m_handle, CameraCallback, this);
        if (result != 0)
        {
            Debug.Write(wxString::Format("Altaircam_StartPullModeWithCallback failed with code %d\n", result));
            return true;
        }
        m_capturing = true;
        m_discardCnt = m_framesToDiscard;
    }

    int frameSize = frame.GetWidth() * frame.GetHeight();

    int poll = wxMin(duration, 100);

    while (true) // frame discard loop
    {
        CameraWatchdog watchdog(duration, duration + GetTimeoutMs() + 10000); // total timeout is 2 * duration + 15s (typically)

        // do not wait here, as we will miss a frame most likely, leading to poor flow of frames.
        //        if (WorkerThread::MilliSleep(duration, WorkerThread::INT_ANY) &&
        //            (WorkerThread::TerminateRequested() || StopCapture()))
        //        {
        //            return true;
        //        }

        while (true) // PullImage retry loop
        {
            if (m_frameReady)
            {
                m_frameReady = false;

                if (SUCCEEDED(m_sdk.PullImage(m_handle, m_buffer, 8, &width, &height)))
                    break;
            }
            WorkerThread::MilliSleep(poll, WorkerThread::INT_ANY);
            if (WorkerThread::InterruptRequested())
            {
                StopCapture();
                return true;
            }
            if (watchdog.Expired())
            {
                Debug.AddLine("Altair: getimagedata failed");
                StopCapture();
                DisconnectWithAlert(CAPT_FAIL_TIMEOUT);
                return true;
            }
        }

        if (!m_discardCnt)
            break;

        Debug.Write(wxString::Format("Altair: discard frame %u\n", m_discardCnt));

        --m_discardCnt;

    } // discard loop

    for (unsigned int i = 0; i < img.NPixels; i++)
        img.ImageData[i] = m_buffer[i];

    if (options & CAPTURE_SUBTRACT_DARK)
        SubtractDark(img);
    if (m_isColor && Binning == 1 && (options & CAPTURE_RECON))
        QuickLRecon(img);

    return false;
}

inline static int GetAltairDirection(int direction)
{
    switch (direction)
    {
    default:
    case NORTH:
        return 0;
    case EAST:
        return 2;
    case WEST:
        return 3;
    case SOUTH:
        return 1;
    }
}

bool AltairCamera::ST4PulseGuideScope(int direction, int duration)
{
    int d = GetAltairDirection(direction);
    m_sdk.ST4PlusGuide(m_handle, d, duration);

    return false;
}

// -----------------------------------------------------------------------------
// Modern Altair Camera driver (altaircam.dll, ALTAIR_CAM_CURRENT)
// Supports 16-bit (default) / 8-bit, hardware 1x1/2x2 binning with automatic
// fallback to PHD2 default digital/software binning (1..4), ROI subframes,
// software trigger, cooler, and ST4 pulse guiding.
// -----------------------------------------------------------------------------

struct AltairCamModern
{
    enum HwBinMode
    {
        HWBIN_NONE = 0,
        HWBIN_API = 1,
        HWBIN_ESIZE = 2,
    };

    SDKLib m_sdk;
    HAltaircam m_h;
    void *m_buffer;
    void *m_tmpbuf;
    wxByte m_bpp; // bits per pixel: 8 or 16
    bool m_isColor;
    bool m_hasGuideOutput;
    bool m_hasBinSkip;
    double m_devicePixelSize;
    int m_minGain;
    int m_maxGain;
    int m_defaultGainPct;
    wxSize m_maxSize;
    wxSize m_curSize;
    wxRect m_roi;
    wxByte m_curBin;
    wxByte m_maxBinning;
    HwBinMode m_hwBinMode;
    unsigned int m_bin2ResIdx;
    wxString m_binMethod;
    bool m_started;
    unsigned int m_captureResult;
    wxMutex m_lock;
    wxCondition m_cond;

    AltairCamModern()
        : m_h(nullptr), m_buffer(nullptr), m_tmpbuf(nullptr), m_bpp(16), m_isColor(false), m_hasGuideOutput(false),
          m_hasBinSkip(false), m_devicePixelSize(3.75), m_minGain(0), m_maxGain(0), m_defaultGainPct(0), m_curBin(1),
          m_maxBinning(4), m_hwBinMode(HWBIN_NONE), m_bin2ResIdx(0), m_started(false), m_captureResult(0), m_cond(m_lock)
    {
    }

    ~AltairCamModern()
    {
        ::free(m_buffer);
        ::free(m_tmpbuf);
    }

    int gain_pct(int val) const
    {
        if (m_maxGain <= m_minGain)
            return 0;
        return (val - m_minGain) * 100 / (m_maxGain - m_minGain);
    }

    int cam_gain(int pct) const { return m_minGain + pct * (m_maxGain - m_minGain) / 100; }

    void StopCapture()
    {
        if (m_started)
        {
            HRESULT hr;
            if (FAILED(hr = m_sdk.Stop(m_h)))
                Debug.Write(wxString::Format("ALTAIR: Altaircam_Stop failed with status 0x%x\n", hr));
            m_started = false;
        }
    }

    static void __stdcall CamEventCb(unsigned int event, void *arg)
    {
        AltairCamModern *cam = static_cast<AltairCamModern *>(arg);

        switch (event)
        {
        case ALTAIRCAM_EVENT_IMAGE:
        case ALTAIRCAM_EVENT_ERROR:
        case ALTAIRCAM_EVENT_DISCONNECTED:
        case ALTAIRCAM_EVENT_NOFRAMETIMEOUT:
        case ALTAIRCAM_EVENT_NOPACKETTIMEOUT:
        case ALTAIRCAM_EVENT_TRIGGERFAIL:
            {
                wxMutexLocker lck(cam->m_lock);
                cam->m_captureResult = event;
            }
            cam->m_cond.Broadcast();
            break;
        default:
            break;
        }
    }

    void StartCapture()
    {
        if (m_started)
            return;

        HRESULT hr;
        if (FAILED(hr = m_sdk.StartPullModeWithCallback(m_h, &CamEventCb, this)))
        {
            Debug.Write(wxString::Format("ALTAIR: Altaircam_StartPullModeWithCallback failed with status 0x%x\n", hr));
            return;
        }

        m_started = true;
    }

    bool _PullImage(void *buf, wxSize *sz)
    {
        HRESULT hr;
        unsigned int width, height;
        if (SUCCEEDED(hr = m_sdk.PullImage(m_h, buf, 0, &width, &height)))
        {
            sz->x = width;
            sz->y = height;
            return true;
        }
        Debug.Write(wxString::Format("ALTAIR: PullImage failed with status 0x%x\n", hr));
        return false;
    }

    bool UseHardwareBinning() const { return m_hwBinMode != HWBIN_NONE; }

    bool UseCpuSoftwareBinning() const { return !UseHardwareBinning() && m_isColor; }

    static unsigned int DigitalBinningVal(unsigned int binning)
    {
        switch (binning)
        {
        default:
        case 1:
            return 1;
        case 2:
            return 0x82;
        case 3:
            return 0x83;
        case 4:
            return 0x84;
        }
    }

    bool PullImage(void *buf, wxSize *sz)
    {
        if (m_curBin == 1 || !UseCpuSoftwareBinning())
            return _PullImage(buf, sz);

        if (!_PullImage(m_tmpbuf, sz))
            return false;
        if (m_bpp == 8)
            BinPixels8(buf, m_tmpbuf, *sz, m_curBin);
        else
            BinPixels16(buf, m_tmpbuf, *sz, m_curBin);
        sz->x /= m_curBin;
        sz->y /= m_curBin;
        return true;
    }

    bool GetOption(unsigned int option, int *val)
    {
        if (!m_sdk.get_Option)
            return false;
        HRESULT hr;
        if (SUCCEEDED(hr = m_sdk.get_Option(m_h, option, val)))
            return true;
        Debug.Write(wxString::Format("ALTAIR: get_Option(%u) failed with status 0x%x\n", option, hr));
        return false;
    }

    bool SetOption(unsigned int option, int val)
    {
        HRESULT hr;
        if (SUCCEEDED(hr = m_sdk.put_Option(m_h, option, val)))
            return true;
        Debug.Write(wxString::Format("ALTAIR: put_Option(%u, %d) failed with status 0x%x\n", option, val, hr));
        return false;
    }

    void DetectHwBinning(unsigned long long modelFlag)
    {
        m_hwBinMode = HWBIN_NONE;
        m_maxBinning = 1;
        m_bin2ResIdx = 0;
        m_binMethod.clear();
        m_hasBinSkip = (modelFlag & ALTAIRCAM_FLAG_BINSKIP_SUPPORTED) != 0;

        // 1) Prefer explicit Hardware Binning API if supported by both DLL and camera
        if (m_sdk.get_BinningNumber && m_sdk.get_BinningValue && m_sdk.put_Binning)
        {
            int binNum = m_sdk.get_BinningNumber(m_h);
            if (binNum > 0)
            {
                bool has2x2 = false;
                for (unsigned int i = 0; i < static_cast<unsigned int>(binNum); ++i)
                {
                    const char *val = nullptr;
                    if (SUCCEEDED(m_sdk.get_BinningValue(m_h, i, &val)) && val && strcmp(val, "2x2") == 0)
                    {
                        has2x2 = true;
                        break;
                    }
                }
                if (has2x2)
                {
                    wxString firstNonSkip;
                    if (m_sdk.get_BinningMethod)
                    {
                        for (unsigned int i = 0; ; ++i)
                        {
                            const char *meth = nullptr;
                            if (FAILED(m_sdk.get_BinningMethod(m_h, i, &meth)) || !meth)
                                break;
                            if (strcmp(meth, "Average") == 0)
                            {
                                m_binMethod = _T("Average");
                                break;
                            }
                            if (strcmp(meth, "Add") == 0 && m_binMethod.empty())
                                m_binMethod = _T("Add");
                            if (strcmp(meth, "Skip") != 0 && firstNonSkip.empty())
                                firstNonSkip = wxString::FromUTF8(meth);
                        }
                    }
                    if (m_binMethod.empty())
                        m_binMethod = firstNonSkip;

                    m_hwBinMode = HWBIN_API;
                    m_maxBinning = 2;
                }
            }
        }

        // 2) Fallback to hardware resolution index (eSize + put_Mode(0) for bin)
        if (m_hwBinMode == HWBIN_NONE && m_sdk.get_ResolutionNumber && m_sdk.put_eSize)
        {
            int resNum = m_sdk.get_ResolutionNumber(m_h);
            int halfW = m_maxSize.x / 2;
            int halfH = m_maxSize.y / 2;
            for (unsigned int i = 1; resNum > 1 && i < static_cast<unsigned int>(resNum); ++i)
            {
                int w = 0, h = 0;
                if (FAILED(m_sdk.get_Resolution(m_h, i, &w, &h)) || w <= 0 || h <= 0)
                    continue;
                int num = 0, den = 0;
                bool hasRatio = m_sdk.get_ResolutionRatio && SUCCEEDED(m_sdk.get_ResolutionRatio(m_h, i, &num, &den));
                bool is2x2Ratio = hasRatio && ((num == 2 && den == 1) || (num == 1 && den == 2));
                bool isHalfSize = (w == halfW && h == halfH);
                if (isHalfSize || (is2x2Ratio && w < m_maxSize.x && h < m_maxSize.y))
                {
                    m_hwBinMode = HWBIN_ESIZE;
                    m_bin2ResIdx = i;
                    m_maxBinning = 2;
                    if (isHalfSize)
                        break;
                }
            }
        }

        if (m_hwBinMode == HWBIN_NONE)
        {
            // Camera does not support hardware binning: fall back to PHD2 default digital/software binning (1..4)
            m_maxBinning = 4;
        }

        Debug.Write(wxString::Format("ALTAIR: hw binning mode=%d maxBinning=%u bin2ResIdx=%u binSkip=%d method=%s\n",
                                     static_cast<int>(m_hwBinMode), static_cast<unsigned int>(m_maxBinning), m_bin2ResIdx,
                                     m_hasBinSkip ? 1 : 0, m_binMethod));
    }

    bool SetBinning(unsigned int binning)
    {
        if (binning < 1)
            binning = 1;
        if (binning > m_maxBinning)
            binning = m_maxBinning;

        if (!UseHardwareBinning())
        {
            if (!UseCpuSoftwareBinning())
            {
                if (!SetOption(ALTAIRCAM_OPTION_BINNING, DigitalBinningVal(binning)))
                    return false;
            }
            else
            {
                m_sdk.put_Option(m_h, ALTAIRCAM_OPTION_BINNING, 1);
            }
            m_curBin = static_cast<wxByte>(binning);
            m_curSize.Set(m_maxSize.x / binning, m_maxSize.y / binning);
            Debug.Write(wxString::Format("ALTAIR: fallback %s binning set to %ux%u, size=%dx%d\n",
                                         UseCpuSoftwareBinning() ? "software" : "digital", binning, binning, m_curSize.x,
                                         m_curSize.y));
            return true;
        }

        StopCapture();
        SetRoi(wxRect()); // clear ROI before changing hardware resolution

        // Ensure SDK digital binning is disabled so only hardware binning is active
        m_sdk.put_Option(m_h, ALTAIRCAM_OPTION_BINNING, 1);

        HRESULT hr = S_OK;
        if (m_hwBinMode == HWBIN_API && m_sdk.put_Binning)
        {
            const char *val = (binning == 2) ? "2x2" : "1x1";
            wxCharBuffer methBuf = m_binMethod.ToUTF8();
            const char *meth = m_binMethod.empty() ? nullptr : methBuf.data();
            hr = m_sdk.put_Binning(m_h, val, meth);
            if (FAILED(hr))
            {
                Debug.Write(wxString::Format("ALTAIR: put_Binning(%s, %s) failed with status 0x%x\n", val,
                                             meth ? meth : "(null)", hr));
                return false;
            }
        }
        else if (m_hwBinMode == HWBIN_ESIZE && m_sdk.put_eSize)
        {
            if (m_hasBinSkip)
            {
                HRESULT hrMode = m_sdk.put_Mode(m_h, 0); // bin, don't skip
                if (FAILED(hrMode))
                    Debug.Write(wxString::Format("ALTAIR: put_Mode(0) failed with status 0x%x\n", hrMode));
            }
            unsigned int resIdx = (binning == 2) ? m_bin2ResIdx : 0;
            hr = m_sdk.put_eSize(m_h, resIdx);
            if (FAILED(hr))
            {
                Debug.Write(wxString::Format("ALTAIR: put_eSize(%u) failed with status 0x%x\n", resIdx, hr));
                return false;
            }
        }

        int curW = 0, curH = 0;
        if (m_sdk.get_Size && SUCCEEDED(m_sdk.get_Size(m_h, &curW, &curH)) && curW > 0 && curH > 0)
        {
            m_curSize.Set(curW, curH);
        }
        else
        {
            m_curSize.Set(m_maxSize.x / binning, m_maxSize.y / binning);
        }

        m_curBin = static_cast<wxByte>(binning);
        Debug.Write(wxString::Format("ALTAIR: hardware binning set to %ux%u, size=%dx%d\n", binning, binning, m_curSize.x,
                                     m_curSize.y));
        return true;
    }

    bool SetRoi(const wxRect& roi)
    {
        unsigned int x, y, w, h;

        if (roi.IsEmpty())
        {
            x = y = w = h = 0;
        }
        else
        {
            int refHeight = UseHardwareBinning() ? m_curSize.GetHeight() : m_maxSize.GetHeight();
            x = roi.GetLeft();
            y = refHeight - (roi.GetTop() + roi.GetHeight());
            w = roi.GetWidth();
            h = roi.GetHeight();
        }

        HRESULT hr;
        if (FAILED(hr = m_sdk.put_Roi(m_h, x, y, w, h)))
        {
            Debug.Write(wxString::Format("ALTAIR: put_Roi(%u,%u,%u,%u) failed with status 0x%x\n", x, y, w, h, hr));
            return false;
        }

        m_roi = roi;
        return true;
    }
};

class AltairCameraCurrent : public GuideCamera
{
    AltairCamModern m_cam;

public:
    AltairCameraCurrent();
    ~AltairCameraCurrent();

    bool CanSelectCamera() const override { return true; }
    bool EnumCameras(wxArrayString& names, wxArrayString& ids) override;
    bool HasNonGuiCapture() override { return true; }
    wxByte BitsPerPixel() override { return m_cam.m_bpp; }
    bool Capture(int duration, usImage& img, int options, const wxRect& subframe) override;
    bool Connect(const wxString& camId) override;
    bool Disconnect() override;
    bool ST4HasGuideOutput() override { return m_cam.m_hasGuideOutput; }
    bool ST4HasNonGuiMove() override { return true; }
    bool ST4PulseGuideScope(int direction, int duration) override;
    void ShowPropertyDialog() override;
    bool GetDevicePixelSize(double *devPixelSize) override;
    int GetDefaultCameraGain() override { return m_cam.m_defaultGainPct; }
    bool SetCoolerOn(bool on) override;
    bool SetCoolerSetpoint(double temperature) override;
    bool GetCoolerStatus(bool *on, double *setpoint, double *power, double *temperature) override;
    bool GetSensorTemperature(double *temperature) override;
};

struct AltairModernDlg : public wxDialog
{
    wxRadioButton *m_bpp8;
    wxRadioButton *m_bpp16;
    AltairModernDlg();
};

AltairModernDlg::AltairModernDlg() : wxDialog(wxGetApp().GetTopWindow(), wxID_ANY, _("Altair Camera Properties"))
{
    SetSizeHints(wxDefaultSize, wxDefaultSize);

    wxBoxSizer *bSizer12 = new wxBoxSizer(wxVERTICAL);
    wxStaticBoxSizer *sbSizer3 = new wxStaticBoxSizer(new wxStaticBox(this, wxID_ANY, _("Camera Mode")), wxHORIZONTAL);

    m_bpp8 = new wxRadioButton(this, wxID_ANY, _("8-bit"));
    m_bpp16 = new wxRadioButton(this, wxID_ANY, _("16-bit"));
    sbSizer3->Add(m_bpp8, 0, wxALL, 5);
    sbSizer3->Add(m_bpp16, 0, wxALL, 5);
    bSizer12->Add(sbSizer3, 1, wxEXPAND, 5);

    wxStdDialogButtonSizer *sdbSizer2 = new wxStdDialogButtonSizer();
    wxButton *sdbSizer2OK = new wxButton(this, wxID_OK);
    wxButton *sdbSizer2Cancel = new wxButton(this, wxID_CANCEL);
    sdbSizer2->AddButton(sdbSizer2OK);
    sdbSizer2->AddButton(sdbSizer2Cancel);
    sdbSizer2->Realize();
    bSizer12->Add(sdbSizer2, 0, wxALL | wxEXPAND, 5);

    SetSizer(bSizer12);
    Layout();
    Fit();

    Centre(wxBOTH);
}

AltairCameraCurrent::AltairCameraCurrent()
{
    Name = _T("Altair Camera");
    PropertyDialogType = PROPDLG_WHEN_DISCONNECTED;
    Connected = false;
    m_cam.m_hasGuideOutput = true;
    HasSubframes = true;
    HasGainControl = true;
    m_cam.m_defaultGainPct = GuideCamera::GetDefaultCameraGain();
    int value = pConfig->Profile.GetInt("/camera/Altair/bpp", 16);
    m_cam.m_bpp = value == 8 ? 8 : 16;
    MaxBinning = 4;
}

AltairCameraCurrent::~AltairCameraCurrent() { }

void AltairCameraCurrent::ShowPropertyDialog()
{
    AltairModernDlg dlg;
    int value = pConfig->Profile.GetInt("/camera/Altair/bpp", m_cam.m_bpp);
    if (value == 8)
        dlg.m_bpp8->SetValue(true);
    else
        dlg.m_bpp16->SetValue(true);
    if (dlg.ShowModal() == wxID_OK)
    {
        wxByte newBpp = dlg.m_bpp8->GetValue() ? 8 : 16;
        m_cam.m_bpp = newBpp;
        pConfig->Profile.SetInt("/camera/Altair/bpp", m_cam.m_bpp);
        if (IsSaturationByADU())
        {
            unsigned short curSat = GetSaturationADU();
            if (newBpp == 8 && curSat > 255)
            {
                Debug.Write(wxString::Format("ALTAIR: adjusting SaturationADU from %u to 255 for 8-bit mode\n", curSat));
                SetSaturationByADU(true, 255);
            }
            else if (newBpp == 16 && curSat > 0 && curSat <= 255)
            {
                Debug.Write(wxString::Format("ALTAIR: adjusting SaturationADU from %u to 65535 for 16-bit mode\n", curSat));
                SetSaturationByADU(true, 65535);
            }
        }
    }
}

bool AltairCameraCurrent::EnumCameras(wxArrayString& names, wxArrayString& ids)
{
    if (!m_cam.m_sdk.Load())
        return true;

    AltaircamDeviceV2 ai[ALTAIRCAM_MAX];
    unsigned int numCameras = Enum(m_cam.m_sdk, ai);
    Debug.Write(wxString::Format("ALTAIR: found %u cameras\n", numCameras));

    for (unsigned int i = 0; i < numCameras; i++)
    {
        Debug.Write(wxString::Format("ALTAIR: cam %u: %s,%s\n", i + 1, ai[i].id, ai[i].displayname));
        names.Add(ai[i].displayname);
        ids.Add(ai[i].id);
    }

    return false;
}

bool AltairCameraCurrent::Connect(const wxString& camIdArg)
{
    if (!m_cam.m_sdk.Load())
        return CamConnectFailed(_("Failed to load Altair camera SDK."));

    AltaircamDeviceV2 ai[ALTAIRCAM_MAX];
    unsigned int numCameras = Enum(m_cam.m_sdk, ai);
    Debug.Write(wxString::Format("ALTAIR: connect: found %u cameras\n", numCameras));

    if (numCameras == 0)
        return CamConnectFailed(_("No Altair cameras detected"));

    wxString camId(camIdArg);
    if (camId == DEFAULT_CAMERA_ID)
        camId = ai[0].id;

    const AltaircamDeviceV2 *info = nullptr;
    for (unsigned int i = 0; i < numCameras; i++)
    {
        if (camId == ai[i].id)
        {
            info = &ai[i];
            Debug.Write(wxString::Format("ALTAIR: found matching camera [%s,%s] at idx %d\n", ai[i].id, ai[i].displayname, i));
            break;
        }
        Debug.Write(wxString::Format("ALTAIR: skip camera [%s,%s] at idx %d\n", ai[i].id, ai[i].displayname, i));
    }
    if (info == nullptr)
        return CamConnectFailed(_("Specified Altair Camera not found."));

    if (!m_cam.m_sdk.Trigger || !(info->model->flag & ALTAIRCAM_FLAG_TRIGGER_SOFTWARE))
        return CamConnectFailed(_("Camera does not support software trigger"));

    m_cam.m_h = m_cam.m_sdk.Open(info->id);
    if (m_cam.m_h == nullptr)
        return CamConnectFailed(_("Failed to open Altair Camera."));

    Connected = true;

    HRESULT hr;
    if (FAILED(hr = m_cam.m_sdk.Stop(m_cam.m_h)))
        Debug.Write(wxString::Format("ALTAIR: Altaircam_Stop failed with status 0x%x\n", hr));
    m_cam.m_started = false;

    Name = info->displayname;
    HasSubframes = (info->model->flag & ALTAIRCAM_FLAG_ROI_HARDWARE) != 0;
    m_cam.m_isColor = (info->model->flag & ALTAIRCAM_FLAG_MONO) == 0;
    HasCooler = (info->model->flag & ALTAIRCAM_FLAG_TEC) != 0;
    m_cam.m_hasGuideOutput = (info->model->flag & ALTAIRCAM_FLAG_ST4) != 0;

    Debug.Write(wxString::Format("ALTAIR: isColor = %d, hasCooler = %d, hasST4 = %d\n", m_cam.m_isColor, HasCooler,
                                 m_cam.m_hasGuideOutput));

    if (FAILED(hr = m_cam.m_sdk.get_Resolution(m_cam.m_h, 0, &m_cam.m_maxSize.x, &m_cam.m_maxSize.y)))
    {
        Debug.Write(wxString::Format("ALTAIR: Altaircam_get_Resolution failed with status 0x%x\n", hr));
        Disconnect();
        return CamConnectFailed(_("Failed to get camera resolution for Altair Camera."));
    }
    m_cam.m_curSize = m_cam.m_maxSize;

    m_cam.DetectHwBinning(info->model->flag);
    MaxBinning = m_cam.m_maxBinning;
    if (Binning > MaxBinning)
        Binning = MaxBinning;

    if (!m_cam.SetBinning(Binning))
    {
        Binning = 1;
        if (!m_cam.SetBinning(Binning))
        {
            Disconnect();
            return CamConnectFailed(_("Failed to initialize camera binning."));
        }
    }

    Binning = m_cam.m_curBin;
    FrameSize = m_cam.m_curSize;

    size_t buffer_size = m_cam.m_maxSize.x * m_cam.m_maxSize.y;
    if (m_cam.m_bpp != 8)
        buffer_size *= 2;

    ::free(m_cam.m_buffer);
    m_cam.m_buffer = ::malloc(buffer_size);

    ::free(m_cam.m_tmpbuf);
    m_cam.m_tmpbuf = m_cam.UseCpuSoftwareBinning() ? ::malloc(buffer_size) : nullptr;

    float xSize, ySize;
    m_cam.m_devicePixelSize = 3.75;
    if (SUCCEEDED(hr = m_cam.m_sdk.get_PixelSize(m_cam.m_h, 0, &xSize, &ySize)))
        m_cam.m_devicePixelSize = xSize;
    else
        Debug.Write(wxString::Format("ALTAIR: Altaircam_get_PixelSize failed with status 0x%x\n", hr));

    HasGainControl = false;
    unsigned short minGain, maxGain, defaultGain;
    if (SUCCEEDED(hr = m_cam.m_sdk.get_ExpoAGainRange(m_cam.m_h, &minGain, &maxGain, &defaultGain)))
    {
        m_cam.m_minGain = minGain;
        m_cam.m_maxGain = maxGain;
        HasGainControl = maxGain > minGain;
        m_cam.m_defaultGainPct = m_cam.gain_pct(defaultGain);
        Debug.Write(wxString::Format("ALTAIR: gain range %d .. %d, default = %d (%d%%)\n", minGain, maxGain, defaultGain,
                                     m_cam.m_defaultGainPct));
    }
    else
    {
        Debug.Write(wxString::Format("ALTAIR: Altaircam_get_ExpoAGainRange failed with status 0x%x\n", hr));
    }

    if (FAILED(hr = m_cam.m_sdk.put_Speed(m_cam.m_h, 0)))
        Debug.Write(wxString::Format("ALTAIR: Altaircam_put_Speed(0) failed with status 0x%x\n", hr));

    if (FAILED(hr = m_cam.m_sdk.put_RealTime(m_cam.m_h, 1)))
        Debug.Write(wxString::Format("ALTAIR: Altaircam_put_RealTime(1) failed with status 0x%x\n", hr));

    m_cam.SetRoi(wxRect());

    if (info->model->flag & ALTAIRCAM_FLAG_BINSKIP_SUPPORTED)
    {
        if (FAILED(hr = m_cam.m_sdk.put_Mode(m_cam.m_h, 0)))
            Debug.Write(wxString::Format("ALTAIR: Altaircam_put_Mode(0) failed with status 0x%x\n", hr));
    }

    m_cam.SetOption(ALTAIRCAM_OPTION_PROCESSMODE, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_RAW, 1);
    m_cam.SetOption(ALTAIRCAM_OPTION_BITDEPTH, m_cam.m_bpp == 8 ? 0 : 1);
    m_cam.SetOption(ALTAIRCAM_OPTION_LINEAR, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_COLORMATIX, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_WBGAIN, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_TRIGGER, 1); // software trigger
    m_cam.SetOption(ALTAIRCAM_OPTION_AUTOEXP_POLICY, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_ROTATE, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_UPSIDE_DOWN, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_FFC, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_DFC, 0);
    m_cam.SetOption(ALTAIRCAM_OPTION_SHARPENING, 0);

    if (info->model->flag & ALTAIRCAM_FLAG_CG)
        m_cam.SetOption(ALTAIRCAM_OPTION_CG, 1);

    if (FAILED(hr = m_cam.m_sdk.put_AutoExpoEnable(m_cam.m_h, 0)))
        Debug.Write(wxString::Format("ALTAIR: Altaircam_put_AutoExpoEnable(0) failed with status 0x%x\n", hr));

    if (m_cam.m_sdk.get_Speed)
    {
        unsigned short speed;
        if (SUCCEEDED(hr = m_cam.m_sdk.get_Speed(m_cam.m_h, &speed)))
        {
            Debug.Write(wxString::Format("ALTAIR: speed = %hu, max = %u\n", speed, info->model->maxspeed));
            if (speed != 0)
            {
                Debug.Write("ALTAIR: set speed to 0\n");
                if (FAILED(hr = m_cam.m_sdk.put_Speed(m_cam.m_h, 0)))
                    Debug.Write(wxString::Format("ALTAIR: Altaircam_put_Speed(0) failed with status 0x%x\n", hr));
            }
        }
    }

    if (m_cam.m_sdk.get_RawFormat)
    {
        unsigned int fourcc, rawBpp;
        if (SUCCEEDED(hr = m_cam.m_sdk.get_RawFormat(m_cam.m_h, &fourcc, &rawBpp)))
        {
            Debug.Write(wxString::Format("ALTAIR: raw format = %c%c%c%c bit depth = %u\n", fourcc & 0xff, (fourcc >> 8) & 0xff,
                                         (fourcc >> 16) & 0xff, fourcc >> 24, rawBpp));
        }
    }

    return false;
}

bool AltairCameraCurrent::Disconnect()
{
    m_cam.StopCapture();

    if (m_cam.m_h)
    {
        m_cam.m_sdk.Close(m_cam.m_h);
        m_cam.m_h = nullptr;
    }

    Connected = false;

    ::free(m_cam.m_buffer);
    m_cam.m_buffer = nullptr;
    ::free(m_cam.m_tmpbuf);
    m_cam.m_tmpbuf = nullptr;

    return false;
}

inline static int altair_round_down(int v, int m)
{
    return v & ~(m - 1);
}

inline static int altair_round_up(int v, int m)
{
    return altair_round_down(v + m - 1, m);
}

bool AltairCameraCurrent::Capture(int duration, usImage& img, int options, const wxRect& subframe)
{
    bool useSubframe = UseSubframes && !subframe.IsEmpty();

    wxByte targetBin = wxMin(Binning > 0 ? Binning : static_cast<wxByte>(1), m_cam.m_maxBinning);
    if (targetBin != m_cam.m_curBin)
    {
        if (m_cam.SetBinning(targetBin))
        {
            FrameSize = m_cam.m_curSize;
            useSubframe = false;
        }
    }

    if (img.Init(FrameSize))
    {
        DisconnectWithAlert(CAPT_FAIL_MEMORY);
        return true;
    }

    unsigned int const binning = m_cam.m_curBin;
    bool const hwBin = m_cam.UseHardwareBinning();
    wxRect roi;

    if (useSubframe)
    {
        unsigned int const scale = hwBin ? 1U : binning;
        const wxSize& refSize = hwBin ? m_cam.m_curSize : m_cam.m_maxSize;
        int maxW = altair_round_down(refSize.GetWidth(), 2);
        int maxH = altair_round_down(refSize.GetHeight(), 2);
        int reqLeft = subframe.GetLeft() * scale;
        int reqTop = subframe.GetTop() * scale;
        int reqRight = (subframe.GetRight() + 1) * scale;
        int reqBottom = (subframe.GetBottom() + 1) * scale;
        int left = altair_round_down(reqLeft, 16);
        int top = altair_round_down(reqTop, 16);
        int rightEdge = wxMin(altair_round_up(reqRight, 16), maxW);
        int bottomEdge = wxMin(altair_round_up(reqBottom, 16), maxH);
        int w = rightEdge - left;
        int h = bottomEdge - top;
        if (w < 16)
        {
            left = wxMax(0, rightEdge - 16);
            w = rightEdge - left;
        }
        if (h < 16)
        {
            top = wxMax(0, bottomEdge - 16);
            h = bottomEdge - top;
        }
        if (left >= 0 && top >= 0 && w >= 16 && h >= 16 && left <= reqLeft && top <= reqTop && left + w >= reqRight &&
            top + h >= reqBottom)
        {
            roi = wxRect(left, top, w, h);
        }
        else
        {
            useSubframe = false;
        }
    }

    if (roi != m_cam.m_roi)
    {
        m_cam.StopCapture();
        if (!m_cam.SetRoi(roi))
        {
            useSubframe = false;
            roi = wxRect();
            m_cam.SetRoi(roi);
        }
    }

    unsigned int new_exp = duration * 1000U;
    HRESULT hr;
    unsigned int cur_exp;
    if (FAILED(hr = m_cam.m_sdk.get_ExpoTime(m_cam.m_h, &cur_exp)) || cur_exp != new_exp)
    {
        Debug.Write(wxString::Format("ALTAIR: set exposure %u\n", new_exp));
        if (FAILED(hr = m_cam.m_sdk.put_ExpoTime(m_cam.m_h, new_exp)))
            Debug.Write(wxString::Format("ALTAIR: Altaircam_put_ExpoTime(%u) failed with status 0x%x\n", new_exp, hr));
    }

    unsigned short new_gain = m_cam.cam_gain(GuideCameraGain);
    unsigned short cur_gain;
    if (FAILED(hr = m_cam.m_sdk.get_ExpoAGain(m_cam.m_h, &cur_gain)) || new_gain != cur_gain)
    {
        Debug.Write(wxString::Format("ALTAIR: set gain %d%% %hu\n", GuideCameraGain, new_gain));
        if (FAILED(hr = m_cam.m_sdk.put_ExpoAGain(m_cam.m_h, new_gain)))
            Debug.Write(wxString::Format("ALTAIR: Altaircam_put_ExpoAGain(%u) failed with status 0x%x\n", new_gain, hr));
    }

    {
        wxMutexLocker lck(m_cam.m_lock);
        m_cam.m_captureResult = 0;
    }

    m_cam.StartCapture();

    if (FAILED(hr = m_cam.m_sdk.Trigger(m_cam.m_h, 1)))
        Debug.Write(wxString::Format("ALTAIR: Altaircam_Trigger(1) failed with status 0x%x\n", hr));

    CameraWatchdog watchdog(duration * 102 / 100, GetTimeoutMs());

    {
        wxMutexLocker lck(m_cam.m_lock);
        while (m_cam.m_captureResult == 0 && !WorkerThread::InterruptRequested() && !watchdog.Expired())
        {
            m_cam.m_cond.WaitTimeout(200);
        }
    }

    if (m_cam.m_captureResult != ALTAIRCAM_EVENT_IMAGE)
    {
        if (m_cam.m_captureResult != 0)
        {
            Debug.Write(wxString::Format("ALTAIR: capture failed with status 0x%x\n", m_cam.m_captureResult));

            wxString err;
            switch (m_cam.m_captureResult)
            {
            case ALTAIRCAM_EVENT_DISCONNECTED:
                err = _("Capture failed: the camera disconnected");
                break;
            case ALTAIRCAM_EVENT_NOFRAMETIMEOUT:
            case ALTAIRCAM_EVENT_NOPACKETTIMEOUT:
                err = _("Capture failed: the camera reported a timeout");
                break;
            case ALTAIRCAM_EVENT_ERROR:
            case ALTAIRCAM_EVENT_TRIGGERFAIL:
            default:
                err = _("Capture failed: the camera reported an error");
                break;
            }
            DisconnectWithAlert(err, RECONNECT);
        }
        else if (WorkerThread::InterruptRequested())
        {
            Debug.Write("ALTAIR: interrupt requested\n");
            m_cam.StopCapture();
        }
        else
        {
            Debug.Write("ALTAIR: capture timed-out\n");
            m_cam.StopCapture();
            DisconnectWithAlert(CAPT_FAIL_TIMEOUT);
        }
        return true;
    }

    void *buf;
    wxSize sz;

    if (useSubframe || m_cam.m_bpp == 8)
        buf = m_cam.m_buffer;
    else
        buf = img.ImageData;

    if (!m_cam.PullImage(buf, &sz))
    {
        DisconnectWithAlert(_("Capture failed, unable to pull image data from camera"), RECONNECT);
        return true;
    }

    if (useSubframe)
    {
        img.Subframe = subframe;
        img.Clear();

        int xofs = hwBin ? (subframe.GetLeft() - roi.GetLeft()) : (subframe.GetLeft() * binning - roi.GetLeft()) / binning;
        int yofs = hwBin ? (subframe.GetTop() - roi.GetTop()) : (subframe.GetTop() * binning - roi.GetTop()) / binning;

        int dxr = sz.x - subframe.width - xofs;
        if (m_cam.m_bpp == 8)
        {
            const unsigned char *src = static_cast<unsigned char *>(m_cam.m_buffer) + yofs * sz.x;
            unsigned short *dst = img.ImageData + subframe.GetTop() * FrameSize.GetWidth() + subframe.GetLeft();
            for (int y = 0; y < subframe.height; y++)
            {
                unsigned short *d = dst;
                src += xofs;
                for (int x = 0; x < subframe.width; x++)
                    *d++ = (unsigned short) *src++;
                src += dxr;
                dst += FrameSize.GetWidth();
            }
        }
        else
        {
            const unsigned short *src = static_cast<unsigned short *>(m_cam.m_buffer) + yofs * sz.x;
            unsigned short *dst = img.ImageData + subframe.GetTop() * FrameSize.GetWidth() + subframe.GetLeft();
            for (int y = 0; y < subframe.height; y++)
            {
                src += xofs;
                memcpy(dst, src, subframe.width * sizeof(unsigned short));
                src += subframe.width + dxr;
                dst += FrameSize.GetWidth();
            }
        }
    }
    else
    {
        if (m_cam.m_bpp == 8)
        {
            const unsigned char *src = static_cast<unsigned char *>(m_cam.m_buffer);
            for (unsigned int i = 0; i < img.NPixels; i++)
                img.ImageData[i] = *src++;
        }
    }

    if (options & CAPTURE_SUBTRACT_DARK)
        SubtractDark(img);
    if (m_cam.m_isColor && binning == 1 && (options & CAPTURE_RECON))
        QuickLRecon(img);

    return false;
}

bool AltairCameraCurrent::ST4PulseGuideScope(int direction, int duration)
{
    int d = GetAltairDirection(direction);

    MountWatchdog watchdog(duration, 5000);

    HRESULT hr;
    if (FAILED(hr = m_cam.m_sdk.ST4PlusGuide(m_cam.m_h, d, duration)))
    {
        Debug.Write(wxString::Format("ALTAIR: Altaircam_ST4PlusGuide(%d,%d) failed status = 0x%x\n", d, duration, hr));
        return true;
    }

    if (!m_cam.m_sdk.ST4PlusGuideState)
    {
        WorkerThread::MilliSleep(duration, WorkerThread::INT_ANY);
        return false;
    }

    while (true)
    {
        long elapsed = watchdog.Time();
        unsigned long delay = elapsed < duration ? wxMin(duration - elapsed, 200) : 10;
        wxMilliSleep(delay);
        if (m_cam.m_sdk.ST4PlusGuideState(m_cam.m_h) != S_OK)
            return false;
        if (WorkerThread::TerminateRequested())
            return true;
        if (watchdog.Expired())
        {
            m_cam.m_sdk.ST4PlusGuide(m_cam.m_h, 4 /* STOP */, 1);
            Debug.Write("ALTAIR: Mount watchdog timed-out waiting for ST4 pulse to finish\n");
            return true;
        }
    }
}

bool AltairCameraCurrent::GetDevicePixelSize(double *devPixelSize)
{
    if (!Connected)
        return true;

    *devPixelSize = m_cam.m_devicePixelSize;
    return false;
}

bool AltairCameraCurrent::SetCoolerOn(bool on)
{
    return m_cam.SetOption(ALTAIRCAM_OPTION_TEC, on ? 1 : 0) ? false : true;
}

bool AltairCameraCurrent::SetCoolerSetpoint(double temperature)
{
    int val = (int) (temperature * 10.);
    int range = 0;
    if (m_cam.GetOption(ALTAIRCAM_OPTION_TECTARGET_RANGE, &range))
    {
        int minVal = (short) (range & 0xffff);
        int maxVal = (short) ((range >> 16) & 0xffff);
        if (maxVal > minVal)
        {
            val = wxMax(val, minVal);
            val = wxMin(val, maxVal);
        }
    }

    return m_cam.SetOption(ALTAIRCAM_OPTION_TECTARGET, val) ? false : true;
}

bool AltairCameraCurrent::GetCoolerStatus(bool *on, double *setpoint, double *power, double *temperature)
{
    bool err = false;
    int onval, targ, vcur, vmax;

    if (m_cam.GetOption(ALTAIRCAM_OPTION_TEC, &onval))
        *on = onval != 0;
    else
        err = true;

    if (m_cam.GetOption(ALTAIRCAM_OPTION_TECTARGET, &targ))
        *setpoint = targ / 10.0;
    else
        err = true;

    if (m_cam.GetOption(ALTAIRCAM_OPTION_TEC_VOLTAGE, &vcur) &&
        m_cam.GetOption(ALTAIRCAM_OPTION_TEC_VOLTAGE_MAX, &vmax) && vmax > 0)
    {
        *power = vcur * 100.0 / vmax;
    }
    else
        err = true;

    if (GetSensorTemperature(temperature))
        err = true;

    return err;
}

bool AltairCameraCurrent::GetSensorTemperature(double *temperature)
{
    if (!m_cam.m_sdk.get_Temperature)
        return true;

    HRESULT hr;
    short val;

    if (FAILED(hr = m_cam.m_sdk.get_Temperature(m_cam.m_h, &val)))
    {
        Debug.Write(wxString::Format("ALTAIR: Altaircam_get_Temperature failed with status 0x%x\n", hr));
        return true;
    }

    *temperature = val / 10.0;
    return false;
}

GuideCamera *AltairCameraFactory::MakeAltairCamera(AltairCamType type)
{
    if (type == ALTAIR_CAM_CURRENT)
        return new AltairCameraCurrent();
    return new AltairCamera(type);
}

#endif // Altaircam_ASI
