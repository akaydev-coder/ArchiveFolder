#pragma once

#include <Windows.h>
#include <PropIdl.h>

#include <cstdint>

// Minimal ABI declarations for the stable 7-Zip plugin interface. The GUID
// layout and vtables mirror CPP/7zip/{IStream.h,Archive/IArchive.h} upstream.
namespace archivefolder::sevenzip {

inline constexpr GUID IID_ISequentialInStream{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x03, 0x00, 0x01, 0x00, 0x00}};
inline constexpr GUID IID_IInStream{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x03, 0x00, 0x03, 0x00, 0x00}};
inline constexpr GUID IID_IInArchive{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x06, 0x00, 0x60, 0x00, 0x00}};
inline constexpr GUID IID_ISequentialOutStream{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x03, 0x00, 0x02, 0x00, 0x00}};
inline constexpr GUID IID_IProgress{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00}};
inline constexpr GUID IID_IArchiveExtractCallback{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x06, 0x00, 0x20, 0x00, 0x00}};
inline constexpr GUID IID_IArchiveOpenCallback{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x06, 0x00, 0x10, 0x00, 0x00}};
inline constexpr GUID IID_ICryptoGetTextPassword{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x05, 0x00, 0x10, 0x00, 0x00}};
inline constexpr GUID IID_IArchiveOpenVolumeCallback{
    0x23170F69, 0x40C1, 0x278A, {0x00, 0x00, 0x00, 0x06, 0x00, 0x30, 0x00, 0x00}};

struct ISequentialInStream : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE Read(void* data, std::uint32_t size,
                                         std::uint32_t* processed_size) = 0;
};

struct IInStream : ISequentialInStream {
  virtual HRESULT STDMETHODCALLTYPE Seek(std::int64_t offset,
                                         std::uint32_t seek_origin,
                                         std::uint64_t* new_position) = 0;
};

struct ISequentialOutStream : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE Write(const void* data, std::uint32_t size,
                                           std::uint32_t* processed_size) = 0;
};

struct IProgress : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE SetTotal(std::uint64_t total) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetCompleted(const std::uint64_t* completed) = 0;
};

struct IArchiveExtractCallback : IProgress {
  virtual HRESULT STDMETHODCALLTYPE GetStream(std::uint32_t index,
                                               ISequentialOutStream** stream,
                                               std::int32_t ask_mode) = 0;
  virtual HRESULT STDMETHODCALLTYPE PrepareOperation(std::int32_t ask_mode) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetOperationResult(std::int32_t result) = 0;
};

struct IArchiveOpenCallback : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE SetTotal(const std::uint64_t* files,
                                              const std::uint64_t* bytes) = 0;
  virtual HRESULT STDMETHODCALLTYPE SetCompleted(const std::uint64_t* files,
                                                  const std::uint64_t* bytes) = 0;
};

struct ICryptoGetTextPassword : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* password) = 0;
};

struct IArchiveOpenVolumeCallback : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetProperty(PROPID property,
                                                 PROPVARIANT* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetStream(const wchar_t* name,
                                               IInStream** stream) = 0;
};

struct IInArchive : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE Open(IInStream* stream,
                                         const std::uint64_t* max_check_start,
                                         IArchiveOpenCallback* callback) = 0;
  virtual HRESULT STDMETHODCALLTYPE Close() = 0;
  virtual HRESULT STDMETHODCALLTYPE GetNumberOfItems(std::uint32_t* count) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetProperty(std::uint32_t index,
                                                 PROPID property,
                                                 PROPVARIANT* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE Extract(const std::uint32_t* indices,
                                             std::uint32_t count,
                                             std::int32_t test_mode,
                                             IArchiveExtractCallback* callback) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetArchiveProperty(PROPID property,
                                                        PROPVARIANT* value) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetNumberOfProperties(std::uint32_t* count) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetPropertyInfo(std::uint32_t index,
                                                     BSTR* name,
                                                     PROPID* property,
                                                     VARTYPE* type) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetNumberOfArchiveProperties(
      std::uint32_t* count) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetArchivePropertyInfo(std::uint32_t index,
                                                            BSTR* name,
                                                            PROPID* property,
                                                            VARTYPE* type) = 0;
};

enum ItemProperty : PROPID {
  kPath = 3,
  kIsDirectory = 6,
  kSize = 7,
  kPackedSize = 8,
  kModifiedTime = 12,
  kEncrypted = 15,
  kMethod = 22,
};

}  // namespace archivefolder::sevenzip
