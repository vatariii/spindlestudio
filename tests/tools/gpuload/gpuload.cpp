// SPDX-License-Identifier: GPL-2.0-or-later
//
// Spindle QA GPU load: a deterministic Direct3D 11 workload for the Stage 4
// soak and the comparative benchmark. It is a test tool, not part of the app.
//
// Every frame it draws a heavy, invisible pass (a fixed shader loop into an
// off-screen 2560x1440 target) and a light, visible pass (a slowly moving
// shape on a gradient) that a broadcaster captures as a window. The visible
// picture is smooth on purpose, so a long recording of it stays small.
//
// The heavy pass is calibrated once: for the first --calibrate seconds the
// loop count is steered until the whole GPU's 3D engine is busy --target per
// cent (as Task Manager counts it: the sum over every process). After that the
// count is fixed, so the work per frame is the same for the rest of the run.
// A guard lowers it by a tenth if the 3D engine stays above --cap per cent for
// five seconds in a row, and says so in the report. --loops N skips the
// calibration and uses N from the first frame to the last, so two runs
// (Spindle Studio and stock OBS Studio in the comparison) get exactly the same
// work per frame: the guard is off then (it would lower the load for the app
// that leaves the GPU less headroom, and the two would no longer be compared
// under the same load). The report says which ("guard"), and obs_bench.py
// treats a fixed-loop run whose loop count changed as invalid.
//
//   gpuload.exe --target 85 --seconds 14400 --report out.json [--calibrate 60]
//               [--cap 92] [--parent <pid>] [--stop-file <path>] [--fps 60]
//               [--loops N]
//
// It ends at --seconds, when the stop file appears, when the parent process
// ends, or when its window is closed. Nothing is written but the report.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <timeapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "pdh.lib")

namespace {

template<typename T> void release(T *&p)
{
	if (p) {
		p->Release();
		p = nullptr;
	}
}

struct Options {
	double target = 85.0;
	double cap = 92.0;
	double seconds = 600.0;
	double calibrate = 60.0;
	int fps = 60;
	int loops = 0;
	DWORD parent = 0;
	std::wstring stopFile;
	std::wstring report;
	int width = 1280;
	int height = 720;
};

bool parse(int argc, wchar_t **argv, Options &o)
{
	for (int i = 1; i < argc; ++i) {
		const std::wstring a = argv[i];
		const bool more = i + 1 < argc;
		auto num = [&](double &v) {
			if (!more)
				return false;
			v = _wtof(argv[++i]);
			return true;
		};
		if (a == L"--target") {
			if (!num(o.target))
				return false;
		} else if (a == L"--cap") {
			if (!num(o.cap))
				return false;
		} else if (a == L"--seconds") {
			if (!num(o.seconds))
				return false;
		} else if (a == L"--calibrate") {
			if (!num(o.calibrate))
				return false;
		} else if (a == L"--fps" && more) {
			o.fps = _wtoi(argv[++i]);
		} else if (a == L"--loops" && more) {
			o.loops = std::clamp(_wtoi(argv[++i]), 0, 200000);
		} else if (a == L"--parent" && more) {
			o.parent = DWORD(wcstoul(argv[++i], nullptr, 10));
		} else if (a == L"--stop-file" && more) {
			o.stopFile = argv[++i];
		} else if (a == L"--report" && more) {
			o.report = argv[++i];
		} else {
			return false;
		}
	}
	o.target = std::clamp(o.target, 5.0, 95.0);
	o.cap = std::clamp(o.cap, o.target + 1.0, 99.0);
	o.fps = std::clamp(o.fps, 10, 240);
	o.calibrate = std::clamp(o.calibrate, 5.0, 600.0);
	return true;
}

// The whole GPU's 3D engine use, in per cent: the sum of every process's
// "engtype_3D" engine counters, as Task Manager shows it.
class GpuCounter {
public:
	bool open()
	{
		if (PdhOpenQueryW(nullptr, 0, &m_query) != ERROR_SUCCESS)
			return false;
		if (PdhAddEnglishCounterW(m_query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &m_counter) !=
		    ERROR_SUCCESS)
			return false;
		PdhCollectQueryData(m_query);
		return true;
	}
	~GpuCounter()
	{
		if (m_query)
			PdhCloseQuery(m_query);
	}
	// Call about once a second; returns -1 when no value is available.
	double sample()
	{
		if (!m_query || PdhCollectQueryData(m_query) != ERROR_SUCCESS)
			return -1;
		DWORD bytes = 0, count = 0;
		PDH_STATUS st = PdhGetFormattedCounterArrayW(m_counter, PDH_FMT_DOUBLE, &bytes, &count, nullptr);
		if (st != PDH_MORE_DATA)
			return -1;
		m_buf.resize(bytes);
		auto *items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(m_buf.data());
		st = PdhGetFormattedCounterArrayW(m_counter, PDH_FMT_DOUBLE, &bytes, &count, items);
		if (st != ERROR_SUCCESS)
			return -1;
		double sum = 0;
		for (DWORD i = 0; i < count; ++i)
			if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
				sum += items[i].FmtValue.doubleValue;
		return std::min(sum, 100.0);
	}

private:
	PDH_HQUERY m_query = nullptr;
	PDH_HCOUNTER m_counter = nullptr;
	std::vector<unsigned char> m_buf;
};

const char *kShader = R"hlsl(
cbuffer Frame : register(b0) {
	float time;
	uint loops;
	float2 size;
};
Texture2D<float4> heavyTex : register(t0);
SamplerState pointSampler : register(s0);

struct VsOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };

VsOut vs(uint id : SV_VertexID) {
	VsOut o;
	float2 uv = float2((id << 1) & 2, id & 2);
	o.uv = uv;
	o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
	return o;
}

// The heavy pass: a fixed loop of dependent arithmetic per pixel.
float4 psHeavy(VsOut i) : SV_Target {
	float2 p = i.uv * 7.0 + time * 0.01;
	float a = 0.0;
	[loop] for (uint k = 0; k < loops; ++k) {
		p = float2(sin(p.y * 1.31 + a), cos(p.x * 1.17 - a));
		a += dot(p, p) * 0.071;
	}
	return float4(frac(a), p, 1.0);
}

// The visible pass: a gradient and a soft disc moving on a slow circle.
float4 psVisible(VsOut i) : SV_Target {
	float3 top = float3(0.10, 0.12, 0.20), bottom = float3(0.22, 0.16, 0.30);
	float3 c = lerp(top, bottom, i.uv.y);
	float2 centre = float2(0.5 + 0.30 * cos(time * 0.4), 0.5 + 0.25 * sin(time * 0.4));
	float2 d = (i.uv - centre) * float2(size.x / size.y, 1.0);
	float disc = smoothstep(0.16, 0.15, length(d));
	c = lerp(c, float3(0.95, 0.62, 0.28), disc);
	// Keep the heavy result alive: one texel, weighted to nothing visible.
	c += heavyTex.SampleLevel(pointSampler, float2(0.5, 0.5), 0).rgb * 1e-6;
	return float4(c, 1.0);
}
)hlsl";

struct FrameConstants {
	float time;
	UINT loops;
	float size[2];
};

bool g_closed = false;

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg) {
	case WM_CLOSE:
		g_closed = true;
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	case WM_MOUSEACTIVATE:
		return MA_NOACTIVATE; // never take the focus from the person at the desk
	default:
		return DefWindowProcW(hwnd, msg, wp, lp);
	}
}

std::string jsonEscape(const std::wstring &w)
{
	std::string out;
	for (wchar_t c : w) {
		if (c == L'"' || c == L'\\') {
			out += '\\';
			out += char(c);
		} else if (c < 0x20 || c > 0x7e) {
			char buf[8];
			std::snprintf(buf, sizeof(buf), "\\u%04x", unsigned(c));
			out += buf;
		} else {
			out += char(c);
		}
	}
	return out;
}

struct Sample {
	double t;
	double gpu3d;
	double heavyMs;
	UINT loops;
	double fps;
};

struct Event {
	double t;
	std::string what;
};

} // namespace

int wmain(int argc, wchar_t **argv)
{
	Options o;
	if (!parse(argc, argv, o)) {
		std::fwprintf(stderr, L"usage: gpuload --target 85 --seconds 600 --report out.json [--calibrate 60] "
				      L"[--cap 92] [--parent pid] [--stop-file path] [--fps 60] [--loops N]\n");
		return 2;
	}
	HANDLE parent = o.parent ? OpenProcess(SYNCHRONIZE, FALSE, o.parent) : nullptr;
	timeBeginPeriod(1);

	WNDCLASSW wc{};
	wc.lpfnWndProc = wndProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.lpszClassName = L"SpindleQaGpuLoad";
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	RegisterClassW(&wc);
	RECT r{0, 0, o.width, o.height};
	AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
	HWND hwnd = CreateWindowExW(WS_EX_NOACTIVATE, wc.lpszClassName, L"Spindle QA GPU load", WS_OVERLAPPEDWINDOW, 40, 40,
				    r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);
	if (!hwnd)
		return 3;
	ShowWindow(hwnd, SW_SHOWNOACTIVATE);

	ID3D11Device *dev = nullptr;
	ID3D11DeviceContext *ctx = nullptr;
	const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
	if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &dev,
				     nullptr, &ctx)))
		return 4;
	IDXGIDevice *dxgiDev = nullptr;
	IDXGIAdapter *adapter = nullptr;
	IDXGIFactory2 *factory = nullptr;
	dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgiDev));
	dxgiDev->GetAdapter(&adapter);
	adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(&factory));
	DXGI_ADAPTER_DESC adesc{};
	adapter->GetDesc(&adesc);

	DXGI_SWAP_CHAIN_DESC1 sd{};
	sd.Width = UINT(o.width);
	sd.Height = UINT(o.height);
	sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	sd.SampleDesc.Count = 1;
	sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	sd.BufferCount = 2;
	sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	IDXGISwapChain1 *swap = nullptr;
	if (FAILED(factory->CreateSwapChainForHwnd(dev, hwnd, &sd, nullptr, nullptr, &swap)))
		return 5;
	factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
	ID3D11Texture2D *back = nullptr;
	ID3D11RenderTargetView *backRtv = nullptr;
	swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&back));
	dev->CreateRenderTargetView(back, nullptr, &backRtv);

	// The off-screen target of the heavy pass.
	D3D11_TEXTURE2D_DESC td{};
	td.Width = 2560;
	td.Height = 1440;
	td.MipLevels = 1;
	td.ArraySize = 1;
	td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	td.SampleDesc.Count = 1;
	td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	ID3D11Texture2D *heavy = nullptr;
	ID3D11RenderTargetView *heavyRtv = nullptr;
	ID3D11ShaderResourceView *heavySrv = nullptr;
	dev->CreateTexture2D(&td, nullptr, &heavy);
	dev->CreateRenderTargetView(heavy, nullptr, &heavyRtv);
	dev->CreateShaderResourceView(heavy, nullptr, &heavySrv);

	auto compile = [&](const char *entry, const char *target, ID3DBlob **out) {
		ID3DBlob *err = nullptr;
		const HRESULT hr = D3DCompile(kShader, std::strlen(kShader), "gpuload", nullptr, nullptr, entry, target,
					      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &err);
		if (err) {
			std::fprintf(stderr, "%s\n", static_cast<const char *>(err->GetBufferPointer()));
			err->Release();
		}
		return SUCCEEDED(hr);
	};
	ID3DBlob *vsb = nullptr, *psh = nullptr, *psv = nullptr;
	if (!compile("vs", "vs_5_0", &vsb) || !compile("psHeavy", "ps_5_0", &psh) || !compile("psVisible", "ps_5_0", &psv))
		return 6;
	ID3D11VertexShader *vs = nullptr;
	ID3D11PixelShader *psHeavy = nullptr, *psVisible = nullptr;
	dev->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs);
	dev->CreatePixelShader(psh->GetBufferPointer(), psh->GetBufferSize(), nullptr, &psHeavy);
	dev->CreatePixelShader(psv->GetBufferPointer(), psv->GetBufferSize(), nullptr, &psVisible);

	D3D11_BUFFER_DESC cbd{};
	cbd.ByteWidth = sizeof(FrameConstants);
	cbd.Usage = D3D11_USAGE_DEFAULT;
	cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	ID3D11Buffer *cb = nullptr;
	dev->CreateBuffer(&cbd, nullptr, &cb);
	D3D11_SAMPLER_DESC smp{};
	smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	ID3D11SamplerState *sampler = nullptr;
	dev->CreateSamplerState(&smp, &sampler);

	// GPU time of the heavy pass, read a few frames late.
	constexpr int kRing = 4;
	ID3D11Query *disjoint[kRing]{}, *tsBegin[kRing]{}, *tsEnd[kRing]{};
	for (int i = 0; i < kRing; ++i) {
		D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
		dev->CreateQuery(&qd, &disjoint[i]);
		qd.Query = D3D11_QUERY_TIMESTAMP;
		dev->CreateQuery(&qd, &tsBegin[i]);
		dev->CreateQuery(&qd, &tsEnd[i]);
	}

	GpuCounter gpu;
	const bool haveCounter = gpu.open();
	std::vector<Sample> samples;
	std::vector<Event> events;
	auto clock0 = std::chrono::steady_clock::now();
	auto now = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - clock0).count(); };

	UINT loops = o.loops > 0 ? UINT(o.loops) : 64;
	const bool fixedLoops = o.loops > 0;
	bool calibrated = fixedLoops;
	double integral = 0;
	int overCap = 0;
	double heavyMsAvg = 0;
	int heavyCount = 0;
	double lastSample = 0, lastSecond = 0;
	double utilSum = 0;
	int utilCount = 0;
	unsigned long long frame = 0;
	unsigned long long framesInSecond = 0;
	double fpsNow = 0;
	const double frameSec = 1.0 / o.fps;
	HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	std::string endReason = "time";

	for (;;) {
		MSG msg;
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			if (msg.message == WM_QUIT)
				g_closed = true;
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		const double t = now();
		if (g_closed) {
			endReason = "window closed";
			break;
		}
		if (t >= o.seconds)
			break;
		if (parent && WaitForSingleObject(parent, 0) == WAIT_OBJECT_0) {
			endReason = "parent ended";
			break;
		}
		if (!o.stopFile.empty() && (frame % o.fps) == 0 && GetFileAttributesW(o.stopFile.c_str()) != INVALID_FILE_ATTRIBUTES) {
			endReason = "stop file";
			break;
		}

		const int slot = int(frame % kRing);
		FrameConstants fc{float(double(frame) * frameSec), loops, {float(o.width), float(o.height)}};
		ctx->UpdateSubresource(cb, 0, nullptr, &fc, 0, 0);
		ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx->VSSetShader(vs, nullptr, 0);
		ctx->PSSetConstantBuffers(0, 1, &cb);
		ctx->PSSetSamplers(0, 1, &sampler);

		ctx->Begin(disjoint[slot]);
		ctx->End(tsBegin[slot]);
		ID3D11ShaderResourceView *noSrv = nullptr;
		ctx->PSSetShaderResources(0, 1, &noSrv);
		ctx->OMSetRenderTargets(1, &heavyRtv, nullptr);
		D3D11_VIEWPORT hv{0, 0, float(td.Width), float(td.Height), 0, 1};
		ctx->RSSetViewports(1, &hv);
		ctx->PSSetShader(psHeavy, nullptr, 0);
		ctx->Draw(3, 0);
		ctx->End(tsEnd[slot]);
		ctx->End(disjoint[slot]);

		ctx->OMSetRenderTargets(1, &backRtv, nullptr);
		D3D11_VIEWPORT vv{0, 0, float(o.width), float(o.height), 0, 1};
		ctx->RSSetViewports(1, &vv);
		ctx->PSSetShaderResources(0, 1, &heavySrv);
		ctx->PSSetShader(psVisible, nullptr, 0);
		ctx->Draw(3, 0);
		swap->Present(0, 0);

		// The heavy pass of a few frames ago.
		if (frame >= kRing - 1) {
			const int old = int((frame + 1) % kRing);
			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
			UINT64 b = 0, e = 0;
			if (ctx->GetData(disjoint[old], &dj, sizeof(dj), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !dj.Disjoint &&
			    ctx->GetData(tsBegin[old], &b, sizeof(b), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
			    ctx->GetData(tsEnd[old], &e, sizeof(e), D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && e > b) {
				heavyMsAvg += double(e - b) * 1000.0 / double(dj.Frequency);
				++heavyCount;
			}
		}
		++frame;
		++framesInSecond;

		// Once a second: measure, steer while calibrating, guard afterwards.
		if (t - lastSecond >= 1.0) {
			fpsNow = double(framesInSecond) / (t - lastSecond);
			framesInSecond = 0;
			lastSecond = t;
			const double util = haveCounter ? gpu.sample() : -1;
			if (util >= 0) {
				utilSum += util;
				++utilCount;
			}
			const double heavyMs = heavyCount ? heavyMsAvg / heavyCount : 0;
			if (!calibrated) {
				if (util >= 0) {
					// Proportional-integral steering of the loop count, in steps of
					// a few per cent, with the heavy pass kept inside the frame.
					const double err = o.target - util;
					integral = std::clamp(integral + err, -200.0, 200.0);
					double factor = 1.0 + 0.012 * err + 0.002 * integral;
					factor = std::clamp(factor, 0.80, 1.25);
					if (heavyMs > frameSec * 1000.0 * 0.85 && factor > 1.0)
						factor = 1.0;
					loops = UINT(std::clamp(double(loops) * factor, 4.0, 200000.0));
				}
				if (t >= o.calibrate) {
					calibrated = true;
					char buf[160];
					std::snprintf(buf, sizeof(buf), "calibrated: %u loops, heavy pass %.2f ms, 3D engine %.1f %%",
						      loops, heavyMs, util);
					events.push_back({t, buf});
				}
			} else if (util >= 0 && !fixedLoops) {
				// The guard; never with --loops (see the top of this file).
				overCap = util > o.cap ? overCap + 1 : 0;
				if (overCap >= 5) {
					loops = std::max<UINT>(4, UINT(loops * 0.9));
					overCap = 0;
					char buf[160];
					std::snprintf(buf, sizeof(buf), "above the %.0f %% cap for 5 s: loops lowered to %u", o.cap, loops);
					events.push_back({t, buf});
				}
			}
			heavyMsAvg = 0;
			heavyCount = 0;
			if (t - lastSample >= 10.0 || samples.empty()) {
				samples.push_back({t, util, heavyMs, loops, fpsNow});
				lastSample = t;
			}
		}

		// Pace to --fps without spinning.
		const double next = double(frame) * frameSec;
		const double wait = next - now();
		if (wait > 0.0015 && timer) {
			LARGE_INTEGER due;
			due.QuadPart = -LONGLONG((wait - 0.001) * 1e7);
			SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
			WaitForSingleObject(timer, 100);
		}
		while (now() < next)
			YieldProcessor();
	}

	const double ran = now();
	if (!o.report.empty()) {
		FILE *f = nullptr;
		if (_wfopen_s(&f, o.report.c_str(), L"wb") == 0 && f) {
			std::fprintf(f, "{\n \"tool\": \"spindle-qa-gpuload\",\n \"adapter\": \"%s\",\n",
				     jsonEscape(adesc.Description).c_str());
			std::fprintf(f, " \"targetPercent\": %.1f,\n \"capPercent\": %.1f,\n \"fps\": %d,\n", o.target, o.cap, o.fps);
			std::fprintf(f, " \"fixedLoops\": %d,\n \"guard\": %s,\n", o.loops, fixedLoops ? "false" : "true");
			std::fprintf(f, " \"ranSeconds\": %.1f,\n \"frames\": %llu,\n \"ended\": \"%s\",\n", ran, frame,
				     endReason.c_str());
			std::fprintf(f, " \"counter\": %s,\n \"meanGpu3dPercent\": %.2f,\n \"finalLoops\": %u,\n",
				     haveCounter ? "true" : "false", utilCount ? utilSum / utilCount : -1.0, loops);
			std::fprintf(f, " \"events\": [");
			for (size_t i = 0; i < events.size(); ++i)
				std::fprintf(f, "%s\n  {\"t\": %.1f, \"what\": \"%s\"}", i ? "," : "", events[i].t, events[i].what.c_str());
			std::fprintf(f, "\n ],\n \"samples\": [");
			for (size_t i = 0; i < samples.size(); ++i)
				std::fprintf(f, "%s\n  {\"t\": %.1f, \"gpu3d\": %.1f, \"heavyMs\": %.3f, \"loops\": %u, \"fps\": %.1f}",
					     i ? "," : "", samples[i].t, samples[i].gpu3d, samples[i].heavyMs, samples[i].loops,
					     samples[i].fps);
			std::fprintf(f, "\n ]\n}\n");
			std::fclose(f);
		}
	}

	if (timer)
		CloseHandle(timer);
	for (int i = 0; i < kRing; ++i) {
		release(disjoint[i]);
		release(tsBegin[i]);
		release(tsEnd[i]);
	}
	release(sampler);
	release(cb);
	release(psVisible);
	release(psHeavy);
	release(vs);
	release(psv);
	release(psh);
	release(vsb);
	release(heavySrv);
	release(heavyRtv);
	release(heavy);
	release(backRtv);
	release(back);
	release(swap);
	release(factory);
	release(adapter);
	release(dxgiDev);
	release(ctx);
	release(dev);
	if (parent)
		CloseHandle(parent);
	if (IsWindow(hwnd))
		DestroyWindow(hwnd);
	timeEndPeriod(1);
	return 0;
}
