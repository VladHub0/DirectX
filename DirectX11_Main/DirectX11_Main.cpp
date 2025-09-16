#define NOMINMAX
#include <algorithm>
#include <windows.h>
#include <dsound.h> 
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <cmath>
#include <cstdint>
#include <cassert>

#pragma comment(lib, "dsound.lib")  // - подключение библиотеки передеет доп инстреукции линковшмку 
#pragma comment(lib, "dxguid.lib")   
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

using namespace DirectX;

// ===== Утилиты/макросы =====
template<typename T>
void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }
#define HR(expr) do { HRESULT _hr = (expr); if (FAILED(_hr)) return false; } while(0)

// ===== Константы окна =====
static const int WIN_WIDTH = 1280;
static const int WIN_HEIGHT = 720;

// ===== Глобалы Win32/D3D =====
HWND                        g_hWnd = nullptr;
ID3D11Device* g_Device = nullptr;
ID3D11DeviceContext* g_Context = nullptr;
IDXGISwapChain* g_SwapChain = nullptr;
ID3D11RenderTargetView* g_RTV = nullptr;
ID3D11Texture2D* g_DSBuffer = nullptr;
ID3D11DepthStencilView* g_DSV = nullptr;

ID3D11InputLayout* g_InputLayout = nullptr;
ID3D11VertexShader* g_VS = nullptr;
ID3D11PixelShader* g_PS = nullptr;
ID3D11Buffer* g_CB = nullptr; // World/View/Proj/Color

struct SimpleVertex { XMFLOAT3 Pos; };
struct CBData { XMMATRIX World, View, Proj; XMFLOAT4 Color; };

// Геометрия - буферы для куба пирамиды и плоскости (буферы вершин позиция нормаль кординаты uv)
ID3D11Buffer* g_VB_Cube = nullptr, * g_IB_Cube = nullptr; UINT g_CubeIndexCount = 0;
ID3D11Buffer* g_VB_Pyr = nullptr, * g_IB_Pyr = nullptr; UINT g_PyrIndexCount = 0;
ID3D11Buffer* g_VB_Plane = nullptr, * g_IB_Plane = nullptr; UINT g_PlaneIndexCount = 0;

// Камера - ее позиция,  обертка над вектром,чтобы удобнее хранить данные 
XMFLOAT3 g_CameraPos = { 0.0f, 4.0f, -20.0f };
XMFLOAT3 g_CameraUp = { 0.0f, 1.0f,   0.0f };
float g_Yaw = 0.0f, g_Pitch = 0.0f; // - поворот и наклоны 
bool  g_FirstMouse = true;
POINT g_Center{};
float g_Aspect = float(WIN_WIDTH) / float(WIN_HEIGHT);

// Тайминг
LARGE_INTEGER g_Freq{}, g_Prev{}; // - количесво таков в секунду 
float g_DeltaTime = 0.0f; // - разница во времени 

// Инстансы/сцена
struct Instance {
    XMFLOAT3 pos{ 0,0,0 };
    XMFLOAT3 scale{ 1,1,1 };
    float    yaw{ 0 };
    XMFLOAT4 color{ 1,1,1,1 };
    int      type{ 0 }; // 0=cube, 1=pyramid
};
static const int CUBES_X = 3, CUBES_Z = 3;
static const int PYRS_X = 3, PYRS_Z = 3;
Instance g_Cubes[CUBES_X * CUBES_Z];
Instance g_Pyrs[PYRS_X * PYRS_Z];
float    g_Spacing = 6.0f; // увеличенное расстояние между фигурами

LPDIRECTSOUND8        g_DSound = nullptr;
LPDIRECTSOUNDBUFFER   g_PrimaryBuffer = nullptr;





struct WavData {
    WAVEFORMATEX* wfx = nullptr; // - формат аудиотданных 
    BYTE* data = nullptr; // - размер в  байтах 
    UINT32        size = 0; // размер данных в байтах 
    ~WavData() { if (wfx) CoTaskMemFree(wfx); if (data) delete[] data; }
};

struct SoundPool {
    LPDIRECTSOUNDBUFFER* buffers = nullptr; // пул звукового буфера 
    int capacity = 0; // вместимотсть 
    int cursor = 0; // - текуший буфер 
    WavData* wav = nullptr; // указатель на текушею дорожку 
};


enum class Sfx : int {
    MoveForward = 0,  // 1
    MoveBackward,     // 2
    MoveLeft,         // 3
    MoveRight,        // 4
    RotCW,            // 5
    RotCCW,           // 6
    ScaleUp,          // 7
    ScaleDown,        // 8
    Count
};
static const int SFX_COUNT = (int)Sfx::Count;

WavData   g_Sounds[SFX_COUNT];
SoundPool g_Pools[SFX_COUNT];

// ===== Предварительные объявления =====
LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
bool InitWindow(HINSTANCE);
bool InitD3D();
void CleanupD3D();
bool CreateBackbufferTargets(UINT, UINT);
void DestroyBackbufferTargets();
bool CreateShadersAndCB();
bool CreateCubeGeometry();
bool CreatePyramidGeometry();
bool CreatePlaneGeometry();
void InitInstances();

void TickTime();
void ProcessMouseLook();
void UpdateCamera();
void UpdateGroupsByKeys();
bool IsReadyToRender();
void Render();

// Direct Sound
bool InitAudio();
void ShutdownAudio();
bool GenerateTone(float frequency, float durationSec, WavData& out);
bool CreatePoolFor(int idx, int polyphony);
bool LoadAllSfxProcedural();
void PlayEffect(Sfx fx, float volume = 1.0f);

// ===== Шейдеры =====
static const char* VS_SRC =
"cbuffer CB : register(b0) { matrix World; matrix View; matrix Proj; float4 Color; };"
"struct VSIN { float3 Pos: POSITION; };"
"struct VSOUT { float4 Pos: SV_POSITION; float4 Col: COLOR0; };"
"VSOUT main(VSIN i){ VSOUT o;"
"  float4 w = mul(float4(i.Pos,1), World);"
"  float4 v = mul(w, View);"
"  o.Pos = mul(v, Proj);"
"  o.Col = Color;"
"  return o;"
"}";

static const char* PS_SRC =
"struct PSIN { float4 Pos: SV_POSITION; float4 Col: COLOR0; };"
"float4 main(PSIN i): SV_Target { return i.Col; }";

// ===== Entry =====
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) // - точка входа в windows приложение 
{
    if (!InitWindow(hInst) || !InitD3D()) return 0;
    if (!InitAudio()) return 0;
    if (!LoadAllSfxProcedural()) return 0;

    QueryPerformanceFrequency(&g_Freq);
    QueryPerformanceCounter(&g_Prev);

    // Скрыть курсор и зафиксировать центр
    ShowCursor(FALSE);
    RECT rc; GetClientRect(g_hWnd, &rc);
    g_Center.x = rc.right / 2; g_Center.y = rc.bottom / 2;
    ClientToScreen(g_hWnd, &g_Center);
    SetCursorPos(g_Center.x, g_Center.y);

    MSG msg{};
    while (msg.message != WM_QUIT)
    {
        if (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        else {
            TickTime();
            UpdateCamera();
            UpdateGroupsByKeys();
            Render();
        }
    }

    ShowCursor(TRUE);
    ShutdownAudio();
    CleanupD3D();
    return (int)msg.wParam;
}

// ===== Win32 =====
bool InitWindow(HINSTANCE hInst) // - отрисовка окна 
{
    WNDCLASSEX wc{ sizeof(wc) };
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"D3D11WindowClass";
    if (!RegisterClassEx(&wc)) return false;

    RECT rc{ 0,0,WIN_WIDTH,WIN_HEIGHT };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    g_hWnd = CreateWindow(wc.lpszClassName, L"D3D11 Groups + XAudio2 (Procedural)",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hInst, nullptr);
    if (!g_hWnd) return false;
    ShowWindow(g_hWnd, SW_SHOWDEFAULT);
    UpdateWindow(g_hWnd);
    return true;
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) // - реакция на события в окне 
{
    switch (msg)
    {
    case WM_SIZE:
        if (g_Device && g_SwapChain) {
            UINT w = LOWORD(lParam), h = HIWORD(lParam);
            if (w == 0 || h == 0) { DestroyBackbufferTargets(); return 0; }
            g_Aspect = float(w) / float(h);
            DestroyBackbufferTargets();
            if (SUCCEEDED(g_SwapChain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0)))
                CreateBackbufferTargets(w, h);
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) PostQuitMessage(0);
        return 0;
    case WM_DESTROY:
        ShowCursor(TRUE);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProc(hWnd, msg, wParam, lParam);
    }
}

// ===== D3D init/cleanup =====
bool InitD3D() // - инициализация и отчиста буфера в directx и его функциях
{
    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferCount = 2;
    scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = g_hWnd;
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL outLvl{};

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        levels, _countof(levels), D3D11_SDK_VERSION,
        &scd, &g_SwapChain, &g_Device, &outLvl, &g_Context
    );
    if (FAILED(hr)) return false;

    if (!CreateBackbufferTargets(WIN_WIDTH, WIN_HEIGHT)) return false;
    if (!CreateShadersAndCB()) return false;
    if (!CreateCubeGeometry()) return false;
    if (!CreatePyramidGeometry()) return false;
    if (!CreatePlaneGeometry()) return false;
    InitInstances();

    return true;
}

void CleanupD3D()
{
    if (g_Context) g_Context->ClearState();

    SafeRelease(g_IB_Cube); SafeRelease(g_VB_Cube);
    SafeRelease(g_IB_Pyr); SafeRelease(g_VB_Pyr);
    SafeRelease(g_IB_Plane); SafeRelease(g_VB_Plane);

    SafeRelease(g_CB);
    SafeRelease(g_InputLayout);
    SafeRelease(g_VS);
    SafeRelease(g_PS);

    DestroyBackbufferTargets();

    SafeRelease(g_SwapChain);
    SafeRelease(g_Context);
    SafeRelease(g_Device);
}

bool CreateBackbufferTargets(UINT width, UINT height) // функция для вывода цвета и рендера глубины и геометрии и куда это отрисовывать 
{
    ID3D11Texture2D* backBuffer = nullptr;
    HR(g_SwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backBuffer));
    HRESULT hr = g_Device->CreateRenderTargetView(backBuffer, nullptr, &g_RTV);
    SafeRelease(backBuffer);
    if (FAILED(hr)) return false;

    D3D11_TEXTURE2D_DESC ds{};
    ds.Width = width; ds.Height = height;
    ds.MipLevels = 1; ds.ArraySize = 1;
    ds.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    ds.SampleDesc.Count = 1;
    ds.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    HR(g_Device->CreateTexture2D(&ds, nullptr, &g_DSBuffer));
    HR(g_Device->CreateDepthStencilView(g_DSBuffer, nullptr, &g_DSV));

    g_Context->OMSetRenderTargets(1, &g_RTV, g_DSV);

    D3D11_VIEWPORT vp{};
    vp.Width = float(width);
    vp.Height = float(height);
    vp.MinDepth = 0.0f; vp.MaxDepth = 1.0f;
    g_Context->RSSetViewports(1, &vp);

    return true;
}

void DestroyBackbufferTargets()
{
    SafeRelease(g_DSV);
    SafeRelease(g_DSBuffer);
    SafeRelease(g_RTV);
}

bool CreateShadersAndCB()
{
    ID3DBlob* vs = nullptr, * ps = nullptr, * err = nullptr;
    HRESULT hr = D3DCompile(VS_SRC, strlen(VS_SRC), nullptr, nullptr, nullptr,
        "main", "vs_4_0", 0, 0, &vs, &err);
    if (FAILED(hr)) { SafeRelease(err); return false; }
    hr = D3DCompile(PS_SRC, strlen(PS_SRC), nullptr, nullptr, nullptr,
        "main", "ps_4_0", 0, 0, &ps, &err);
    if (FAILED(hr)) { SafeRelease(vs); SafeRelease(err); return false; }

    HR(g_Device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_VS));
    HR(g_Device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_PS));

    D3D11_INPUT_ELEMENT_DESC layout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
          D3D11_INPUT_PER_VERTEX_DATA, 0 }
    };
    HR(g_Device->CreateInputLayout(layout, 1, vs->GetBufferPointer(), vs->GetBufferSize(), &g_InputLayout));
    SafeRelease(vs); SafeRelease(ps);

    g_Context->IASetInputLayout(g_InputLayout);

    UINT cbSize = (sizeof(CBData) + 15) & ~15u;
    D3D11_BUFFER_DESC bd{};
    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = cbSize;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    HR(g_Device->CreateBuffer(&bd, nullptr, &g_CB));

    return true;
}

// ===== Геометрия =====
bool CreateCubeGeometry()
{
    SimpleVertex v[] =
    {
        {{-1,+1,-1}}, {{+1,+1,-1}}, {{+1,+1,+1}}, {{-1,+1,+1}},
        {{-1,-1,-1}}, {{+1,-1,-1}}, {{+1,-1,+1}}, {{-1,-1,+1}},
    };
    DWORD idx[] =
    {
        3,1,0, 2,1,3,   // top
        0,5,4, 1,5,0,   // back
        3,4,7, 0,4,3,   // left
        1,6,5, 2,6,1,   // right
        2,7,6, 3,7,2,   // front
        6,4,5, 7,4,6    // bottom
    };
    g_CubeIndexCount = _countof(idx);

    D3D11_BUFFER_DESC bd{};
    D3D11_SUBRESOURCE_DATA data{};

    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = sizeof(v);
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    data.pSysMem = v;
    HR(g_Device->CreateBuffer(&bd, &data, &g_VB_Cube));

    bd.ByteWidth = sizeof(idx);
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    data.pSysMem = idx;
    HR(g_Device->CreateBuffer(&bd, &data, &g_IB_Cube));

    return true;
}

bool CreatePyramidGeometry()
{
    SimpleVertex v[] =
    {
        {{ 0,+1, 0}}, // 0 top
        {{-1,-1,-1}}, // 1
        {{+1,-1,-1}}, // 2
        {{+1,-1,+1}}, // 3
        {{-1,-1,+1}}, // 4
    };
    DWORD idx[] =
    {
        0,1,2,
        0,2,3,
        0,3,4,
        0,4,1,
        1,4,3,
        1,3,2
    };
    g_PyrIndexCount = _countof(idx);

    D3D11_BUFFER_DESC bd{};
    D3D11_SUBRESOURCE_DATA data{};

    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = sizeof(v);
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    data.pSysMem = v;
    HR(g_Device->CreateBuffer(&bd, &data, &g_VB_Pyr));

    bd.ByteWidth = sizeof(idx);
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    data.pSysMem = idx;
    HR(g_Device->CreateBuffer(&bd, &data, &g_IB_Pyr));

    return true;
}

bool CreatePlaneGeometry()
{
    const float S = 50.0f; // большая земля
    SimpleVertex v[] =
    {
        {{-S, 0, -S}},
        {{+S, 0, -S}},
        {{+S, 0, +S}},
        {{-S, 0, +S}},
    };
    DWORD idx[] = { 0,1,2, 0,2,3 };
    g_PlaneIndexCount = _countof(idx);

    D3D11_BUFFER_DESC bd{};
    D3D11_SUBRESOURCE_DATA data{};

    bd.Usage = D3D11_USAGE_DEFAULT;
    bd.ByteWidth = sizeof(v);
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    data.pSysMem = v;
    HR(g_Device->CreateBuffer(&bd, &data, &g_VB_Plane));

    bd.ByteWidth = sizeof(idx);
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    data.pSysMem = idx;
    HR(g_Device->CreateBuffer(&bd, &data, &g_IB_Plane));

    return true;
}

void InitInstances()
{
    int k = 0;
    for (int z = 0; z < CUBES_Z; ++z)
        for (int x = 0; x < CUBES_X; ++x)
        {
            Instance& it = g_Cubes[k++];
            it.type = 0;
            it.pos = XMFLOAT3((x - CUBES_X / 2) * g_Spacing, 1.0f, (z - CUBES_Z / 2) * g_Spacing);
            it.scale = XMFLOAT3(1, 1, 1);
            it.yaw = 0.0f;
            it.color = XMFLOAT4(1.0f, 0.3f, 0.2f, 1.0f);
        }

    k = 0;
    for (int z = 0; z < PYRS_Z; ++z)
        for (int x = 0; x < PYRS_X; ++x)
        {
            Instance& it = g_Pyrs[k++];
            it.type = 1;
            it.pos = XMFLOAT3((x - PYRS_X / 2) * g_Spacing, 1.0f, (z - PYRS_Z / 2) * g_Spacing + 12.0f);
            it.scale = XMFLOAT3(1, 1, 1);
            it.yaw = 0.0f;
            it.color = XMFLOAT4(0.2f, 0.6f, 1.0f, 1.0f); // RGBA, альфа = 1.0

        }
}

// ===== Обновление =====
void TickTime()
{
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    g_DeltaTime = float(double(now.QuadPart - g_Prev.QuadPart) / double(g_Freq.QuadPart));
    g_Prev = now;
}

void ProcessMouseLook()
{
    POINT pos; GetCursorPos(&pos);

    if (g_FirstMouse)
    {
        RECT rc; GetClientRect(g_hWnd, &rc);
        g_Center.x = rc.right / 2; g_Center.y = rc.bottom / 2;
        ClientToScreen(g_hWnd, &g_Center);
        SetCursorPos(g_Center.x, g_Center.y);
        g_FirstMouse = false;
        return;
    }

    int dx = pos.x - g_Center.x;
    int dy = pos.y - g_Center.y;

    float sensitivity = 0.0025f;
    g_Yaw += dx * sensitivity;
    g_Pitch -= dy * sensitivity;

    if (g_Pitch > XM_PIDIV2 - 0.1f)  g_Pitch = XM_PIDIV2 - 0.1f;
    if (g_Pitch < -XM_PIDIV2 + 0.1f) g_Pitch = -XM_PIDIV2 + 0.1f;

    SetCursorPos(g_Center.x, g_Center.y);
}

void UpdateCamera()
{
    ProcessMouseLook();

    XMVECTOR forward = XMVectorSet(
        cosf(g_Pitch) * sinf(g_Yaw),
        sinf(g_Pitch),
        cosf(g_Pitch) * cosf(g_Yaw),
        0.0f
    );
    XMVECTOR upVec = XMLoadFloat3(&g_CameraUp);
    XMVECTOR right = XMVector3Normalize(XMVector3Cross(upVec, forward));

    float speed = (GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 10.0f : 5.0f;
    float move = speed * g_DeltaTime;

    XMVECTOR camPos = XMLoadFloat3(&g_CameraPos);
    if (GetAsyncKeyState('W') & 0x8000) camPos += forward * move;
    if (GetAsyncKeyState('S') & 0x8000) camPos -= forward * move;
    if (GetAsyncKeyState('A') & 0x8000) camPos -= right * move;
    if (GetAsyncKeyState('D') & 0x8000) camPos += right * move;
    if (GetAsyncKeyState('Q') & 0x8000) camPos += upVec * move;
    if (GetAsyncKeyState('E') & 0x8000) camPos -= upVec * move;
    XMStoreFloat3(&g_CameraPos, camPos);
}

// Edge-трекинг для 1..8 (звук по нажатию)
bool g_KeyPrev1 = false, g_KeyPrev2 = false, g_KeyPrev3 = false, g_KeyPrev4 = false;
bool g_KeyPrev5 = false, g_KeyPrev6 = false, g_KeyPrev7 = false, g_KeyPrev8 = false;

void UpdateGroupsByKeys()
{
    float move = 4.0f * g_DeltaTime;
    float rot = 1.5f * g_DeltaTime;
    float scaleStep = 0.8f * g_DeltaTime;

    float dx = 0.0f, dz = 0.0f, dyaw = 0.0f, dscale = 0.0f;

    // Состояние клавиш
    bool k1 = (GetAsyncKeyState('1') & 0x8000) != 0;
    bool k2 = (GetAsyncKeyState('2') & 0x8000) != 0;
    bool k3 = (GetAsyncKeyState('3') & 0x8000) != 0;
    bool k4 = (GetAsyncKeyState('4') & 0x8000) != 0;
    bool k5 = (GetAsyncKeyState('5') & 0x8000) != 0;
    bool k6 = (GetAsyncKeyState('6') & 0x8000) != 0;
    bool k7 = (GetAsyncKeyState('7') & 0x8000) != 0;
    bool k8 = (GetAsyncKeyState('8') & 0x8000) != 0;

    // Движение/поворот/масштаб (пока удерживается)
    if (k1) dz += move;
    if (k2) dz -= move;
    if (k3) dx -= move;
    if (k4) dx += move;
    if (k5) dyaw += rot;
    if (k6) dyaw -= rot;
    if (k7) dscale += scaleStep;
    if (k8) dscale -= scaleStep;

    // Звук — по фронту нажатия
    if (k1 && !g_KeyPrev1) PlayEffect(Sfx::MoveForward);
    if (k2 && !g_KeyPrev2) PlayEffect(Sfx::MoveBackward);
    if (k3 && !g_KeyPrev3) PlayEffect(Sfx::MoveLeft);
    if (k4 && !g_KeyPrev4) PlayEffect(Sfx::MoveRight);
    if (k5 && !g_KeyPrev5) PlayEffect(Sfx::RotCW);
    if (k6 && !g_KeyPrev6) PlayEffect(Sfx::RotCCW);
    if (k7 && !g_KeyPrev7) PlayEffect(Sfx::ScaleUp);
    if (k8 && !g_KeyPrev8) PlayEffect(Sfx::ScaleDown);

    g_KeyPrev1 = k1; g_KeyPrev2 = k2; g_KeyPrev3 = k3; g_KeyPrev4 = k4;
    g_KeyPrev5 = k5; g_KeyPrev6 = k6; g_KeyPrev7 = k7; g_KeyPrev8 = k8;

    auto apply = [&](Instance* a, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                a[i].pos.x += dx;
                a[i].pos.z += dz;
                a[i].yaw += dyaw;

                if (dscale != 0.0f)
                {
                    a[i].scale.x = std::max(0.2f, a[i].scale.x + dscale);
                    a[i].scale.y = std::max(0.2f, a[i].scale.y + dscale);
                    a[i].scale.z = std::max(0.2f, a[i].scale.z + dscale);
                }
            }
        };
    apply(g_Cubes, _countof(g_Cubes));
    apply(g_Pyrs, _countof(g_Pyrs));
}

bool IsReadyToRender()
{
    return g_Device && g_Context && g_SwapChain && g_RTV && g_DSV && g_CB && g_VS && g_PS && g_InputLayout;
}

// ===== Render =====
void Render()
{
    if (!IsReadyToRender() || IsIconic(g_hWnd)) return;

    const float bg[4] = { 0.06f, 0.09f, 0.12f, 1.0f };
    g_Context->ClearRenderTargetView(g_RTV, bg);
    g_Context->ClearDepthStencilView(g_DSV, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

    XMVECTOR eye = XMLoadFloat3(&g_CameraPos);
    XMVECTOR forward = XMVectorSet(
        cosf(g_Pitch) * sinf(g_Yaw),
        sinf(g_Pitch),
        cosf(g_Pitch) * cosf(g_Yaw),
        0.0f
    );
    XMVECTOR at = XMVectorAdd(eye, forward);
    XMVECTOR up = XMLoadFloat3(&g_CameraUp);

    XMMATRIX View = XMMatrixLookAtLH(eye, at, up);
    XMMATRIX Proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(60.0f), g_Aspect, 0.1f, 500.0f);

    g_Context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_Context->VSSetShader(g_VS, nullptr, 0);
    g_Context->PSSetShader(g_PS, nullptr, 0);
    g_Context->VSSetConstantBuffers(0, 1, &g_CB);

    auto drawMesh = [&](ID3D11Buffer* vb, ID3D11Buffer* ib, UINT indexCount, const XMMATRIX& World, const XMFLOAT4& color)
        {
            if (!vb || !ib) return;
            CBData cb{};
            cb.World = XMMatrixTranspose(World);
            cb.View = XMMatrixTranspose(View);
            cb.Proj = XMMatrixTranspose(Proj);
            cb.Color = color;
            g_Context->UpdateSubresource(g_CB, 0, nullptr, &cb, 0, 0);

            UINT stride = sizeof(SimpleVertex), offset = 0;
            g_Context->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
            g_Context->IASetIndexBuffer(ib, DXGI_FORMAT_R32_UINT, 0);
            g_Context->DrawIndexed(indexCount, 0, 0);
        };

    // Земля
    {
        XMMATRIX World = XMMatrixIdentity();
        drawMesh(g_VB_Plane, g_IB_Plane, g_PlaneIndexCount, World, XMFLOAT4(0.15f, 0.35f, 0.15f, 1.0f));
    }

    // Кубы
    for (int i = 0; i < _countof(g_Cubes); ++i)
    {
        const auto& it = g_Cubes[i];
        XMMATRIX S = XMMatrixScaling(it.scale.x, it.scale.y, it.scale.z);
        XMMATRIX R = XMMatrixRotationY(it.yaw);
        XMMATRIX T = XMMatrixTranslation(it.pos.x, it.pos.y, it.pos.z);
        drawMesh(g_VB_Cube, g_IB_Cube, g_CubeIndexCount, S * R * T, it.color);
    }
    // Пирамиды
    for (int i = 0; i < _countof(g_Pyrs); ++i)
    {
        const auto& it = g_Pyrs[i];
        XMMATRIX S = XMMatrixScaling(it.scale.x, it.scale.y, it.scale.z);
        XMMATRIX R = XMMatrixRotationY(it.yaw);
        XMMATRIX T = XMMatrixTranslation(it.pos.x, it.pos.y, it.pos.z);
        drawMesh(g_VB_Pyr, g_IB_Pyr, g_PyrIndexCount, S * R * T, it.color);
    }

    g_SwapChain->Present(1, 0);
}

// ===== DirectSound: инициализация, генерация тонов, пулы и проигрывание =====
static LONG ToDSVol(float volume01)
{
    if (volume01 <= 0.0001f) return DSBVOLUME_MIN;
    if (volume01 >= 0.999f)  return 0;
    float dB = 20.0f * log10f(volume01);
    LONG ds = LONG(dB * 100.0f);
    if (ds < DSBVOLUME_MIN) ds = DSBVOLUME_MIN;
    if (ds > 0) ds = 0;
    return ds;
}

bool InitAudio()
{
    if (FAILED(DirectSoundCreate8(NULL, &g_DSound, NULL))) return false;
    if (FAILED(g_DSound->SetCooperativeLevel(g_hWnd, DSSCL_PRIORITY))) return false;

    DSBUFFERDESC bd{};
    bd.dwSize = sizeof(bd);
    bd.dwFlags = DSBCAPS_PRIMARYBUFFER;
    if (FAILED(g_DSound->CreateSoundBuffer(&bd, &g_PrimaryBuffer, NULL))) return false;

    WAVEFORMATEX wfx{};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = 44100;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = (wfx.wBitsPerSample / 8) * wfx.nChannels;
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
    g_PrimaryBuffer->SetFormat(&wfx);

    return true;
}


void ShutdownAudio()
{
    for (int i = 0; i < SFX_COUNT; ++i)
    {
        SoundPool& P = g_Pools[i];
        if (P.buffers)
        {
            for (int v = 0; v < P.capacity; ++v)
            {
                if (P.buffers[v]) { P.buffers[v]->Stop(); P.buffers[v]->Release(); }
            }
            delete[] P.buffers;
            P.buffers = nullptr;
        }
        P.capacity = 0; P.cursor = 0; P.wav = nullptr;
    }
    for (int i = 0; i < SFX_COUNT; ++i) g_Sounds[i] = WavData();

    SafeRelease(g_PrimaryBuffer);
    SafeRelease(g_DSound);
}


bool GenerateTone(float frequency, float durationSec, WavData& out)
{
    const int sampleRate = 44100;
    const int samples = int(durationSec * sampleRate);
    int16_t* pcm = new int16_t[samples];

    double phase = 0.0;
    double step = 2.0 * 3.141592653589793 * frequency / sampleRate;

    for (int i = 0; i < samples; ++i)
    {
        double s = std::sin(phase);
        pcm[i] = (int16_t)(s * 32767.0);
        phase += step;
    }

    WAVEFORMATEX* wfx = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEX));
    ZeroMemory(wfx, sizeof(WAVEFORMATEX));
    wfx->wFormatTag = WAVE_FORMAT_PCM;
    wfx->nChannels = 1;
    wfx->nSamplesPerSec = sampleRate;
    wfx->wBitsPerSample = 16;
    wfx->nBlockAlign = wfx->nChannels * wfx->wBitsPerSample / 8;
    wfx->nAvgBytesPerSec = wfx->nSamplesPerSec * wfx->nBlockAlign;

    out.wfx = wfx;
    out.data = (BYTE*)pcm;
    out.size = samples * sizeof(int16_t);
    return true;
}

bool CreatePoolFor(int idx, int polyphony)
{
    if (idx < 0 || idx >= SFX_COUNT) return false;
    SoundPool& P = g_Pools[idx];
    P.capacity = polyphony;
    P.cursor = 0;
    P.buffers = new LPDIRECTSOUNDBUFFER[polyphony]{};
    P.wav = &g_Sounds[idx];

    for (int i = 0; i < polyphony; ++i)
    {
        DSBUFFERDESC desc{};
        desc.dwSize = sizeof(desc);
        desc.dwFlags = DSBCAPS_GLOBALFOCUS | DSBCAPS_CTRLVOLUME;
        desc.dwBufferBytes = P.wav->size;
        desc.lpwfxFormat = P.wav->wfx;

        LPDIRECTSOUNDBUFFER buf = nullptr;
        if (FAILED(g_DSound->CreateSoundBuffer(&desc, &buf, NULL))) return false;

        void* p1; DWORD s1; void* p2; DWORD s2;
        if (SUCCEEDED(buf->Lock(0, P.wav->size, &p1, &s1, &p2, &s2, 0)))
        {
            if (p1 && s1) memcpy(p1, P.wav->data, s1);
            if (p2 && s2) memcpy(p2, P.wav->data + s1, s2);
            buf->Unlock(p1, s1, p2, s2);
        }
        buf->SetVolume(ToDSVol(1.0f));
        P.buffers[i] = buf;
    }
    return true;
}


bool LoadAllSfxProcedural()
{
    // Частоты для 8 эффектов (отличающиеся по тону)
    float freqs[SFX_COUNT] = {
        440.0f, // вперед
        350.0f, // назад
        523.0f, // влево
        659.0f, // вправо
        784.0f, // поворот CW
        880.0f, // поворот CCW
        988.0f, // масштаб +
        262.0f  // масштаб -
    };
    for (int i = 0; i < SFX_COUNT; ++i)
        if (!GenerateTone(freqs[i], 0.25f, g_Sounds[i])) return false;

    const int POLYPHONY = 8; // число параллельных голосов на один эффект
    for (int i = 0; i < SFX_COUNT; ++i)
        if (!CreatePoolFor(i, POLYPHONY)) return false;

    return true;
}

void PlayEffect(Sfx fx, float volume)
{
    int idx = (int)fx;
    if (idx < 0 || idx >= SFX_COUNT) return;
    SoundPool& P = g_Pools[idx];
    if (!P.buffers || P.capacity <= 0) return;

    int vIdx = P.cursor;
    P.cursor = (P.cursor + 1) % P.capacity;

    LPDIRECTSOUNDBUFFER buf = P.buffers[vIdx];
    if (!buf) return;

    buf->Stop();
    buf->SetCurrentPosition(0);
    buf->SetVolume(ToDSVol(volume));
    buf->Play(0, 0, 0);
}

