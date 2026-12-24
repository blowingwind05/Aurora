#pragma once

#include <cstring>
#include <d3d11.h>
#include <wrl/client.h>

namespace platf::dxgi {
  struct cross_adapter_transfer {
    // One reusable pair per encoder, independent of the capture image pool.
    // Keep the original RGB/FP16 layout and let the normal shaders handle
    // rotation, scaling, color conversion and chroma subsampling.
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging, upload;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> upload_view;
    D3D11_TEXTURE2D_DESC layout {};

    HRESULT transfer(ID3D11Texture2D *source, ID3D11Device *reader, ID3D11DeviceContext *reader_ctx,
                     ID3D11Device *device, ID3D11DeviceContext *device_ctx) {
      D3D11_TEXTURE2D_DESC desc {};
      source->GetDesc(&desc);
      // Only packed formats produced by display_vram_t are valid here.
      if (desc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT &&
          desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM &&
          desc.Format != DXGI_FORMAT_B8G8R8X8_UNORM &&
          desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM) return E_INVALIDARG;
      if (!upload_view || layout.Width != desc.Width || layout.Height != desc.Height || layout.Format != desc.Format) {
        upload_view.Reset();
        staging.Reset();
        upload.Reset();
        layout = desc;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.MiscFlags = desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        auto hr = reader->CreateTexture2D(&desc, nullptr, &staging);
        if (FAILED(hr)) return hr;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        hr = device->CreateTexture2D(&desc, nullptr, &upload);
        if (FAILED(hr)) return hr;
        hr = device->CreateShaderResourceView(upload.Get(), nullptr, &upload_view);
        if (FAILED(hr)) return hr;
      }
      reader_ctx->CopyResource(staging.Get(), source);
      D3D11_MAPPED_SUBRESOURCE mapped {};
      auto hr = reader_ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
      if (FAILED(hr)) return hr;
      D3D11_MAPPED_SUBRESOURCE dest {};
      hr = device_ctx->Map(upload.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &dest);
      if (SUCCEEDED(hr)) {
        const auto bytes = desc.Width * (desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? 8u : 4u);
        for (UINT y = 0; y < desc.Height; ++y) {
          std::memcpy(static_cast<unsigned char *>(dest.pData) + y * dest.RowPitch,
                      static_cast<const unsigned char *>(mapped.pData) + y * mapped.RowPitch, bytes);
        }
        device_ctx->Unmap(upload.Get(), 0);
      }
      reader_ctx->Unmap(staging.Get(), 0);
      return hr;
    }
  };
}  // namespace platf::dxgi
