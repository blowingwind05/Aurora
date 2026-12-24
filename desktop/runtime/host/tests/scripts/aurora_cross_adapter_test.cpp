// Standalone Windows GPU test. Link with d3d11, dxgi and dxguid.
// Only synthetic textures are used. No desktop or encoder session is opened.
#include "../../src/platform/windows/aurora_cross_adapter.h"
#include <d3d11_1.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;

static void check(HRESULT hr, int line) {
  if (hr != S_OK) {
    std::fprintf(stderr, "line %d: HRESULT 0x%08lx\n", line, hr);
    std::exit(1);
  }
}
#define CHECK(call) check((call), __LINE__)

struct gpu {
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;

  explicit gpu(IDXGIAdapter1 *adapter) {
    CHECK(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, &device, nullptr, &context));
  }
};

static void run(IDXGIAdapter1 *from, IDXGIAdapter1 *to) {
  gpu capture(from), reader(from), encoder(to);
  ComPtr<ID3D11Device1> opener;
  CHECK(reader.device.As(&opener));
  platf::dxgi::cross_adapter_transfer bridge;
  for (UINT width : {2560u, 317u}) {
    for (auto format : {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R16G16B16A16_FLOAT}) {
      D3D11_TEXTURE2D_DESC desc {};
      desc.Width = width;
      desc.Height = width == 2560 ? 1440 : 113;
      desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
      desc.Format = format;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
      desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
      ComPtr<ID3D11Texture2D> texture, opened, result;
      CHECK(capture.device->CreateTexture2D(&desc, nullptr, &texture));
      ComPtr<IDXGIResource1> resource;
      CHECK(texture.As(&resource));
      HANDLE handle {};
      CHECK(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ, nullptr, &handle));
      CHECK(opener->OpenSharedResource1(handle, IID_PPV_ARGS(&opened)));
      CloseHandle(handle);
      ComPtr<IDXGIKeyedMutex> writer, consumer;
      CHECK(texture.As(&writer));
      CHECK(opened.As(&consumer));
      desc.BindFlags = desc.MiscFlags = 0;
      desc.Usage = D3D11_USAGE_STAGING;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      CHECK(encoder.device->CreateTexture2D(&desc, nullptr, &result));
      const UINT pitch = width * (format == DXGI_FORMAT_B8G8R8A8_UNORM ? 4 : 8);
      std::vector<unsigned char> pixels(pitch * desc.Height);
      for (unsigned frame = 0; frame < 3; ++frame) {
        for (unsigned i = 0; i < pixels.size(); ++i) pixels[i] = i * 7 + i / pitch + frame;
        CHECK(writer->AcquireSync(0, 5000));
        capture.context->UpdateSubresource(texture.Get(), 0, nullptr, pixels.data(), pitch, 0);
        CHECK(writer->ReleaseSync(0));
        CHECK(consumer->AcquireSync(0, 5000));
        CHECK(bridge.transfer(opened.Get(), reader.device.Get(), reader.context.Get(), encoder.device.Get(), encoder.context.Get()));
        CHECK(consumer->ReleaseSync(0));
        encoder.context->CopyResource(result.Get(), bridge.upload.Get());
        D3D11_MAPPED_SUBRESOURCE map {};
        CHECK(encoder.context->Map(result.Get(), 0, D3D11_MAP_READ, 0, &map));
        for (UINT y = 0; y < desc.Height; ++y) {
          if (std::memcmp(pixels.data() + y * pitch, static_cast<unsigned char *>(map.pData) + y * map.RowPitch, pitch)) {
            auto *actual = static_cast<unsigned char *>(map.pData) + y * map.RowPitch;
            UINT x = 0;
            while (actual[x] == pixels[y * pitch + x]) ++x;
            std::fprintf(stderr, "frame %u row %u byte %u: %u != %u, pitch %u\n",
                         frame, y, x, actual[x], pixels[y * pitch + x], map.RowPitch);
            CHECK(E_FAIL);
          }
        }
        encoder.context->Unmap(result.Get(), 0);
      }
      std::printf("PASS %ux%u format %u x3\n", width, desc.Height, unsigned(format));
    }
  }
}

int main() {
  ComPtr<IDXGIFactory1> factory;
  CHECK(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
  std::vector<ComPtr<IDXGIAdapter1>> adapters;
  for (UINT i = 0; ; ++i) {
    ComPtr<IDXGIAdapter1> adapter;
    auto hr = factory->EnumAdapters1(i, &adapter);
    if (hr == DXGI_ERROR_NOT_FOUND) break;
    CHECK(hr);
    DXGI_ADAPTER_DESC1 desc {};
    CHECK(adapter->GetDesc1(&desc));
    if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
    std::printf("GPU %zu: %ls %lx:%lx\n", adapters.size(), desc.Description, desc.AdapterLuid.HighPart, desc.AdapterLuid.LowPart);
    adapters.push_back(adapter);
  }
  if (adapters.size() < 2) return 77;
  for (size_t i = 0; i < adapters.size(); ++i) {
    for (size_t j = 0; j < adapters.size(); ++j) {
      if (i == j) continue;
      std::printf("GPU %zu -> %zu\n", i, j);
      run(adapters[i].Get(), adapters[j].Get());
    }
  }
}
