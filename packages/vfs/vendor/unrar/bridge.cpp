/*
UnRAR source code may be used in any software to handle
      RAR archives without limitations free of charge, but cannot be
      used to develop RAR (WinRAR) compatible archiver and to
      re-create RAR compression algorithm, which is proprietary.
      Distribution of modified UnRAR source code in separate form
      or as a part of other software is permitted, provided that
      full text of this paragraph, starting from "UnRAR source code"
      words, is included in license, or in documentation if license
      is not available, and in source code comments of resulting package.
*/

#include <emscripten.h>
#include "rar.hpp"

// One dedicated worker runs one listing or one extraction. No host file paths
// or destination files: the only I/O is the supplied ordered list and callback.
EM_JS(double, volumeSize, (int part), { return Module['sizes'][part] ?? -1; });
EM_JS(void, readBytes, (int part, double offset, void *dest, int length), {
  Module['readBytes'](part, offset, HEAPU8, dest, length);
});
EM_JS(void, member, (const char *name, double size, double packed, int flags, int part, double offset), {
  Module['member'](UTF8ToString(name), size, packed, flags, part, offset);
});
EM_JS(void, outputBytes, (int ptr, int length), {
  Module['outputBytes'](HEAPU8, ptr, length);
});

class Volumes final : public Archive {
  int64 position = 0, length = 0;
public:
  int part = -1;
  explicit Volumes(CommandData *cmd) : Archive(cmd) { SetProhibitQOpen(true); }
  // UnRAR calls Close/Open virtually from MergeArchive for split data.
  bool Open(const std::wstring &name, uint mode = FMF_READ) override {
    double n = volumeSize(++part);
    if (n < 0) throw RARX_OPEN;
    FileName = name;
    length = (int64)n;
    position = 0;
    return true;
  }
  bool Close() override { length = 0; return true; }
  bool IsOpened() override { return length > 0; }
  int64 FileLength() override { return length; }
  int64 Tell() override { return position; }
  void Seek(int64 offset, int method) override {
    int64 base = method == SEEK_SET ? 0 : method == SEEK_CUR ? position : length;
    if (offset < -base || offset > length - base) throw RARX_BADARC;
    position = base + offset;
  }
  int Read(void *dest, size_t count) override {
    int n = (int)std::min<int64>(length - position, std::min<size_t>(count, INT_MAX));
    if (n) readBytes(part, position, dest, n);
    position += n;
    return n;
  }
  void select(int index) {
    part = index - 1;
    Open(L"data.part001.rar");
    if (!IsArchive(false) || SFXSize || BrokenHeader || FailedHeaderDecryption ||
        (Format != RARFMT15 && Format != RARFMT50)) throw RARX_BADARC;
    if ((Format == RARFMT50 && VolNumber != (uint)index) || (index && !Volume))
      throw RARX_OPEN;
  }
};

static int callback(UINT msg, LPARAM, LPARAM ptr, LPARAM length) {
  if (msg == UCM_PROCESSDATA) outputBytes(ptr, length);
  if (msg == UCM_NEEDPASSWORDW || msg == UCM_NEEDPASSWORD ||
      (msg == UCM_CHANGEVOLUMEW && length == RAR_VOL_ASK)) return -1;
  return 1;
}

static void report(Volumes &arc) {
  auto &h = arc.FileHead;
  if (h.RedirType != FSREDIR_NONE || h.UnknownUnpSize || h.FileName.size() > 4096 ||
      (h.Dir && (h.SplitBefore || h.SplitAfter || h.UnpSize))) throw RARX_BADARC;
  if (h.Encrypted && !arc.GetCommandData()->Password.IsSet()) throw RARX_BADPWD;
  std::string path;
  WideToUtf(h.FileName, path);
  int flags = (h.SplitBefore ? RHDF_SPLITBEFORE : 0) | (h.SplitAfter ? RHDF_SPLITAFTER : 0) |
              (h.Encrypted ? RHDF_ENCRYPTED : 0) | (h.Dir ? RHDF_DIRECTORY : 0) | (h.Solid ? RHDF_SOLID : 0);
  member(path.c_str(), h.UnpSize, h.PackSize, flags, arc.part, arc.CurBlockPos);
}

static void listVolumes(Volumes &arc, CommandData &cmd, int count) {
  bool checked = false, encrypted = false;
  RARFORMAT format = RARFMT_NONE;
  for (int i = 0; i < count; ++i) {
    arc.select(i);
    if (i == 0) {
      format = arc.Format;
      encrypted = arc.Encrypted;
      checked = encrypted;
    }
    if (arc.Format != format || arc.Encrypted != encrypted || (!arc.Volume && count > 1))
      throw RARX_OPEN;
    while (true) {
      if (!arc.ReadHeader() || arc.BrokenHeader || arc.NextBlockPos > arc.FileLength())
        throw RARX_BADARC;
      if (arc.GetHeaderType() == HEAD_ENDARC) {
        auto &end = arc.EndArcHead;
        if (end.NextVolume != (i + 1 < count) || (end.StoreVolNumber && end.VolNumber != i))
          throw RARX_OPEN;
        break;
      }
      if (arc.GetHeaderType() == HEAD_FILE) {
        report(arc);
        auto &h = arc.FileHead;
        // Clear RAR5 headers can verify a supplied password without unpacking.
        if (!checked && h.Encrypted && h.UsePswCheck && format == RARFMT50) {
          RarCheckPassword check;
          check.Set(h.Salt, h.InitV, h.Lg2Count, h.PswCheck);
          if (!check.Check(&cmd.Password)) throw RARX_BADPWD;
          checked = true;
        }
      }
      arc.SeekToNext();
    }
  }
  if (checked) EM_ASM({ Module['verified'] = true; });
}

// Keep the unpack dictionary, not the file data, across a solid group.
static CommandData cmd;
static Volumes arc(&cmd);
static std::unique_ptr<CmdExtract> decoder;

static int failure(RAR_EXIT code) {
  if (code == RARX_OPEN || cmd.DllError == ERAR_EOPEN) return ERAR_EOPEN;
  if (code == RARX_BADPWD || arc.Encrypted || arc.FailedHeaderDecryption ||
      cmd.DllError == ERAR_BAD_PASSWORD || cmd.DllError == ERAR_MISSING_PASSWORD)
    return ERAR_BAD_PASSWORD;
  return ERAR_BAD_DATA;
}

extern "C" EMSCRIPTEN_KEEPALIVE int start(const char *password, int count) {
  try {
    setlocale(LC_ALL, "C.UTF-8");
    ErrHandler.Clean();
    cmd.DllError = 0;
    cmd.Callback = callback;
    cmd.Command = L"T";
    cmd.Test = true;
    cmd.DllOpMode = RAR_TEST;
    cmd.FileArgs.AddString(L"*");
    cmd.VersionControl = 1;
    cmd.MaxAllocate = cmd.WinSizeLimit = 128ULL << 20;
    if (*password) {
      std::wstring wide;
      UtfToWide(password, wide);
      cmd.Password.Set(wide.c_str());
    }
    if (count) listVolumes(arc, cmd, count);
    else decoder.reset(new CmdExtract(&cmd));
    return ErrHandler.GetErrorCode() == RARX_SUCCESS ? 0 : failure(ErrHandler.GetErrorCode());
  } catch (RAR_EXIT code) { return failure(code); }
    catch (...) { return ERAR_NO_MEMORY; }
}

extern "C" EMSCRIPTEN_KEEPALIVE int unpack(int part, double offset) {
  try {
    bool first = arc.part < 0;
    if (arc.part != part) arc.select(part);
    if (first) decoder->ExtractArchiveInit(arc);
    arc.Seek((int64)offset, SEEK_SET);
    size_t n = arc.ReadHeader();
    if (!n || arc.BrokenHeader || arc.GetHeaderType() != HEAD_FILE) throw RARX_BADARC;
    report(arc);
    bool repeat = false;
    if (!decoder->ExtractCurrentFile(arc, n, repeat) || cmd.DllError ||
        arc.BrokenHeader || arc.FileHead.SplitAfter || ErrHandler.GetErrorCode() != RARX_SUCCESS)
      return failure(ErrHandler.GetErrorCode());
    return ERAR_SUCCESS;
  } catch (RAR_EXIT code) { return failure(code); }
    catch (...) { return ERAR_NO_MEMORY; }
}
