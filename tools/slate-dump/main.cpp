// slate-dump: read-only forensics for a slate database file.
//
// Deliberately does NOT go through DiskManager::Open, which writes a header to
// mark the database dirty. You reach for this tool precisely when a file is
// suspect, and an inspection tool that mutates the thing being inspected is
// worse than no tool. Everything here opens read-only and verifies rather than
// trusting.
#include <slate/config.h>
#include <slate/status.h>

#include "common/macros.h"

#include "storage/disk/database_header.h"
#include "storage/disk/file_handle.h"
#include "storage/page/page_layout.h"

#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <span>
#include <string_view>
#include <vector>

namespace slate {
namespace {

int Fail(const std::string& msg) {
  std::fprintf(stderr, "slate-dump: %s\n", msg.c_str());
  return 1;
}

void PrintUsage() {
  std::puts(
      "usage: slate-dump <database> [command]\n"
      "\n"
      "commands:\n"
      "  (none)          header summary\n"
      "  --page N        decode and hexdump page N\n"
      "  --pages         one line per page: type, lsn, checksum status\n"
      "  --freelist      walk the free list\n"
      "  --verify        verify every page's checksum and identity\n"
      "  --help");
}

std::string Uuid(const std::array<std::byte, 16>& u) {
  std::string s;
  for (size_t i = 0; i < u.size(); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) s += '-';
    char buf[3];
    std::snprintf(buf, sizeof(buf), "%02x", static_cast<unsigned>(u[i]));
    s += buf;
  }
  return s;
}

std::string Timestamp(uint64_t unix_nanos) {
  const auto secs = static_cast<std::time_t>(unix_nanos / 1'000'000'000ull);
  char buf[64];
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &secs);
#else
  gmtime_r(&secs, &tm);
#endif
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S UTC", &tm);
  return buf;
}

class Reader {
 public:
  static Result<Reader> Open(const std::string& path) {
    SLATE_ASSIGN_OR_RETURN(auto file, FileHandle::Open(path, OpenFlags::kRead));
    SLATE_ASSIGN_OR_RETURN(const uint64_t size, file.Size());
    Reader r;
    r.file_ = std::move(file);
    r.page_capacity_ = static_cast<uint32_t>(size / kPageSize);
    r.file_size_ = size;
    return r;
  }

  Status Read(page_id_t id, std::vector<std::byte>& out) const {
    out.assign(kPageSize, std::byte{0});
    return file_.ReadAt(static_cast<uint64_t>(id) * kPageSize, out);
  }

  uint32_t page_capacity() const { return page_capacity_; }
  uint64_t file_size() const { return file_size_; }

 private:
  FileHandle file_;
  uint32_t page_capacity_ = 0;
  uint64_t file_size_ = 0;
};

// Pick the newest valid header, exactly as DiskManager does, but report on
// both slots so a damaged one is visible rather than silently skipped.
Result<DatabaseHeader> ReadBestHeader(const Reader& reader, bool verbose) {
  std::vector<std::byte> buf;
  Result<DatabaseHeader> best = Status::Corruption("no valid header slot");
  bool have = false;
  uint64_t best_gen = 0;

  for (const page_id_t slot : {kHeaderPageId, kHeaderMirrorPageId}) {
    std::string state;
    if (Status s = reader.Read(slot, buf); !s.ok()) {
      state = "unreadable: " + s.ToString();
    } else if (Status v = VerifyPage(buf, slot); !v.ok()) {
      state = "INVALID: " + v.ToString();
    } else {
      auto parsed = DatabaseHeader::DecodeFromPage(buf);
      if (!parsed.ok()) {
        state = "INVALID: " + parsed.status().ToString();
      } else {
        state = "ok, generation " + std::to_string(parsed.value().generation);
        if (!have || parsed.value().generation > best_gen) {
          best_gen = parsed.value().generation;
          best = std::move(parsed);
          have = true;
        }
      }
    }
    if (verbose) std::printf("  slot %u (page %u): %s\n", slot, slot, state.c_str());
  }
  if (!have) return Status::Corruption("both header slots are unusable");
  return best;
}

void HexDump(std::span<const std::byte> data, size_t base_offset) {
  for (size_t i = 0; i < data.size(); i += 16) {
    std::printf("  %08zx  ", base_offset + i);
    for (size_t j = 0; j < 16; ++j) {
      if (i + j < data.size()) {
        std::printf("%02x ", static_cast<unsigned>(data[i + j]));
      } else {
        std::printf("   ");
      }
      if (j == 7) std::printf(" ");
    }
    std::printf(" |");
    for (size_t j = 0; j < 16 && i + j < data.size(); ++j) {
      const auto c = static_cast<unsigned char>(data[i + j]);
      std::printf("%c", (c >= 32 && c < 127) ? c : '.');
    }
    std::printf("|\n");
  }
}

int CmdSummary(const Reader& reader) {
  std::printf("file           : %" PRIu64 " bytes, %u pages of %u\n",
              reader.file_size(), reader.page_capacity(), kPageSize);
  std::printf("header slots:\n");
  auto header = ReadBestHeader(reader, /*verbose=*/true);
  if (!header.ok()) return Fail(header.status().ToString());

  const DatabaseHeader& h = header.value();
  std::printf("\nactive header (generation %" PRIu64 ", slot %u)\n",
              h.generation, DatabaseHeader::SlotFor(h.generation));
  std::printf("  uuid              : %s\n", Uuid(h.uuid).c_str());
  std::printf("  created           : %s\n", Timestamp(h.creation_unix_nanos).c_str());
  std::printf("  format version    : %u\n", h.format_version);
  std::printf("  page size         : %u\n", h.page_size);
  std::printf("  page count        : %u (high-water mark)\n", h.page_count);
  std::printf("  clean shutdown    : %s\n", h.clean_shutdown() ? "yes" : "NO (recovery needed)");
  std::printf("  free list head    : ");
  if (h.first_free_page_id == kInvalidPageId) std::printf("(empty)\n");
  else std::printf("%u\n", h.first_free_page_id);
  std::printf("  catalog root      : ");
  if (h.catalog_root_page_id == kInvalidPageId) std::printf("(unset)\n");
  else std::printf("%u\n", h.catalog_root_page_id);
  std::printf("  last checkpoint   : lsn %" PRIu64 "\n", h.last_checkpoint_lsn);
  std::printf("  next txn id       : %" PRIu64 "\n", h.next_txn_id);
  return 0;
}

int CmdPage(const Reader& reader, page_id_t id) {
  if (id >= reader.page_capacity()) {
    return Fail("page " + std::to_string(id) + " is beyond the file (" +
                std::to_string(reader.page_capacity()) + " pages)");
  }
  std::vector<std::byte> buf;
  if (Status s = reader.Read(id, buf); !s.ok()) return Fail(s.ToString());

  const PageHeader h = PageHeader::Decode(buf);
  const uint32_t computed = ComputePageChecksum(buf);

  std::printf("page %u\n", id);
  std::printf("  type          : %s (%u)\n", PageTypeName(h.page_type),
              static_cast<unsigned>(h.page_type));
  std::printf("  stored id     : %u%s\n", h.page_id,
              h.page_id == id ? "" : "   <-- MISDIRECTED WRITE");
  std::printf("  lsn           : %" PRIu64 "\n", h.lsn);
  std::printf("  flags         : 0x%04x\n", h.flags);
  std::printf("  checksum      : stored 0x%08x, computed 0x%08x  %s\n",
              h.checksum, computed, h.checksum == computed ? "ok" : "<-- MISMATCH");
  if (h.page_type == PageType::kFree) {
    std::printf("  free list next: %u\n", LoadU32(buf.data() + PageHeader::kSize));
  }
  std::printf("\n");
  HexDump(buf, 0);
  return 0;
}

int CmdPages(const Reader& reader) {
  std::vector<std::byte> buf;
  std::printf("%8s  %-15s %12s  %s\n", "page", "type", "lsn", "status");
  for (page_id_t id = 0; id < reader.page_capacity(); ++id) {
    if (Status s = reader.Read(id, buf); !s.ok()) {
      std::printf("%8u  %-15s %12s  READ ERROR\n", id, "?", "-");
      continue;
    }
    const PageHeader h = PageHeader::Decode(buf);
    const Status v = VerifyPage(buf, id);
    std::printf("%8u  %-15s %12" PRIu64 "  %s\n", id, PageTypeName(h.page_type), h.lsn,
                v.ok() ? "ok" : v.ToString().c_str());
  }
  return 0;
}

int CmdFreeList(const Reader& reader) {
  auto header = ReadBestHeader(reader, /*verbose=*/false);
  if (!header.ok()) return Fail(header.status().ToString());

  std::vector<std::byte> buf;
  page_id_t cursor = header.value().first_free_page_id;
  uint64_t count = 0;
  std::printf("free list from head %u:\n",
              header.value().first_free_page_id);
  while (cursor != kInvalidPageId) {
    if (cursor >= reader.page_capacity()) return Fail("free list leaves the file at " +
                                                      std::to_string(cursor));
    if (Status s = reader.Read(cursor, buf); !s.ok()) return Fail(s.ToString());
    if (Status v = VerifyPage(buf, cursor); !v.ok()) return Fail(v.ToString());
    const PageHeader h = PageHeader::Decode(buf);
    if (h.page_type != PageType::kFree) {
      return Fail("page " + std::to_string(cursor) + " is on the free list but has type " +
                  PageTypeName(h.page_type));
    }
    std::printf("  %u\n", cursor);
    cursor = LoadU32(buf.data() + PageHeader::kSize);
    if (++count > reader.page_capacity()) return Fail("free list contains a cycle");
  }
  std::printf("%" PRIu64 " free page(s)\n", count);
  return 0;
}

int CmdVerify(const Reader& reader) {
  std::vector<std::byte> buf;
  uint64_t bad = 0;
  for (page_id_t id = 0; id < reader.page_capacity(); ++id) {
    Status s = reader.Read(id, buf);
    if (s.ok()) s = VerifyPage(buf, id);
    if (!s.ok()) {
      std::printf("page %u: %s\n", id, s.ToString().c_str());
      ++bad;
    }
  }
  std::printf("%u page(s) checked, %" PRIu64 " bad\n", reader.page_capacity(), bad);
  return bad == 0 ? 0 : 2;
}

int Main(int argc, char** argv) {
  if (argc < 2 || std::string_view{argv[1]} == "--help") {
    PrintUsage();
    return argc < 2 ? 1 : 0;
  }
  auto reader = Reader::Open(argv[1]);
  if (!reader.ok()) return Fail(reader.status().ToString());

  const std::string_view cmd = (argc >= 3) ? argv[2] : "";
  if (cmd.empty())            return CmdSummary(reader.value());
  if (cmd == "--pages")       return CmdPages(reader.value());
  if (cmd == "--freelist")    return CmdFreeList(reader.value());
  if (cmd == "--verify")      return CmdVerify(reader.value());
  if (cmd == "--page") {
    if (argc < 4) return Fail("--page needs a page number");
    return CmdPage(reader.value(), static_cast<page_id_t>(std::stoul(argv[3])));
  }
  PrintUsage();
  return 1;
}

}  // namespace
}  // namespace slate

int main(int argc, char** argv) { return slate::Main(argc, argv); }
