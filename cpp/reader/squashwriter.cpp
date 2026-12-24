// SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "squashwriter.h"

#include <sqfs/block_processor.h>
#include <sqfs/block_writer.h>
#include <sqfs/compressor.h>
#include <sqfs/dir_writer.h>
#include <sqfs/frag_table.h>
#include <sqfs/id_table.h>
#include <sqfs/inode.h>
#include <sqfs/io.h>
#include <sqfs/meta_writer.h>
#include <sqfs/super.h>

#include <QByteArrayView>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <dirent.h>
#include <fcntl.h>
#include <iostream>
#include <linux/openat2.h>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace image {
namespace {
using namespace std::chrono;
constexpr size_t inputChunk = 128 * 1024;

void check(int code) {
  if (code < 0)
    throw std::runtime_error("SquashFS writer error " + std::to_string(code));
}

template <class T> auto own(T *p) {
  if (!p)
    throw std::runtime_error("Cannot initialize SquashFS writer");
  return std::unique_ptr<T, decltype(&sqfs_destroy)>(p, sqfs_destroy);
}

[[noreturn]] void fail(std::string const &path) {
  throw std::system_error(errno, std::generic_category(), path);
}

struct Descriptor {
  int value;
  Descriptor(int fd, std::string const &name) : value(fd) {
    if (fd < 0)
      fail(name);
  }
  Descriptor(Descriptor const &) = delete;
  Descriptor &operator=(Descriptor const &) = delete;
  ~Descriptor() {
    if (value >= 0)
      ::close(value);
  }

  struct stat info() const {
    struct stat st{};
    if (::fstat(value, &st))
      fail("Reading file information");
    return st;
  }
};

struct Node {
  std::string path;
  struct stat st;
  uint32_t number, parent;
  std::map<std::string, Node *> children;
  uint32_t links = 1;
  uint64_t ref = 0;
  sqfs_inode_generic_t *inode = nullptr;

  Node(std::string name, struct stat info, uint32_t id, uint32_t up)
      : path(std::move(name)), st(info), number(id), parent(up) {}
  Node(Node const &) = delete;
  Node &operator=(Node const &) = delete;
  ~Node() { sqfs_free(inode); }

  Descriptor open(int root, int flags) const {
    open_how how{};
    how.flags = flags | O_CLOEXEC | O_NOFOLLOW;
    how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS;
    return {int(::syscall(SYS_openat2, root, path.c_str(), &how, sizeof(how))),
            path};
  }

  void validate(Descriptor const &fd) const {
    auto now = fd.info();
    if (st.st_dev != now.st_dev || st.st_ino != now.st_ino ||
        st.st_size != now.st_size || st.st_mode != now.st_mode ||
        st.st_ctim.tv_sec != now.st_ctim.tv_sec ||
        st.st_ctim.tv_nsec != now.st_ctim.tv_nsec ||
        st.st_mtim.tv_sec != now.st_mtim.tv_sec ||
        st.st_mtim.tv_nsec != now.st_mtim.tv_nsec)
      throw std::runtime_error("Source changed during image creation: " + path);
  }
};

struct Progress {
  uint64_t files = 0, total = 0, read = 0, input = 0;
  steady_clock::time_point next{};
  bool enabled = std::getenv("KAIRNA_BUILD_TELEMETRY") != nullptr;

  void phase(char const *name) const {
    if (enabled)
      std::cerr << name << std::endl;
  }

  void report(sqfs_file_t *out, bool force = false) {
    if (!enabled || (!force && steady_clock::now() < next))
      return;
    next = steady_clock::now() + milliseconds(150);
    std::cerr << "{\"event\":\"build_metrics\",\"files_processed\":" << files
              << ",\"files_total\":" << total << ",\"bytes_read\":" << read
              << ",\"input_bytes\":" << input
              << ",\"bytes_written\":" << out->get_size(out) << "}"
              << std::endl;
  }
};

// The block processor retains pointers to inode slots until finish(). A deque
// keeps those slots stable and permits iterative traversal of deep trees.
void scan(int root, std::deque<Node> &nodes, Progress &progress) {
  std::map<std::pair<dev_t, ino_t>, Node *> hardlinks;
  for (size_t i = 0; i < nodes.size(); ++i) {
    Node &dir = nodes[i];
    if (!S_ISDIR(dir.st.st_mode))
      continue;
    auto fd = dir.open(root, O_RDONLY | O_DIRECTORY);
    dir.validate(fd);
    auto closeDir = [](DIR *d) { ::closedir(d); };
    std::unique_ptr<DIR, decltype(closeDir)> stream(::fdopendir(fd.value),
                                                    closeDir);
    if (!stream)
      fail(dir.path);
    fd.value = -1; // now owned by stream
    for (;;) {
      errno = 0;
      auto *entry = ::readdir(stream.get());
      if (!entry) {
        if (errno)
          fail(dir.path);
        break;
      }
      std::string name(entry->d_name);
      if (name == "." || name == "..")
        continue;
      if (!QByteArrayView(name).isValidUtf8() || name.size() > 256)
        throw std::runtime_error("Unsupported filename in " + dir.path);
      auto path = i ? dir.path + "/" + name : name;
      struct stat st{};
      if (::fstatat(::dirfd(stream.get()), name.c_str(), &st,
                    AT_SYMLINK_NOFOLLOW))
        fail(path);
      if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode) && !S_ISDIR(st.st_mode))
        throw std::runtime_error("Unsupported special file: " + path);
      if (nodes.size() >= UINT32_MAX - 1)
        throw std::length_error("Too many entries");
      Node *child = nullptr;
      if (S_ISREG(st.st_mode) && st.st_nlink > 1) {
        auto &first = hardlinks[{st.st_dev, st.st_ino}];
        if (first) {
          child = first;
          ++child->links;
        } else {
          first = child =
              &nodes.emplace_back(path, st, nodes.size() + 1, dir.number);
        }
      }
      if (!child)
        child = &nodes.emplace_back(path, st, nodes.size() + 1, dir.number);
      if (!dir.children.emplace(name, child).second)
        throw std::runtime_error("Source changed during scan: " + path);
      if (S_ISREG(st.st_mode)) {
        // Count directory entries like the verified summary, but read each
        // hard-linked inode only once.
        ++progress.total;
        if (child->path == path)
          progress.input += st.st_size;
      }
    }
  }
}

void writeFile(int root, Node &node, sqfs_block_processor_t *processor,
               sqfs_file_t *out, Progress &progress) {
  auto fd = node.open(root, O_RDONLY | O_NONBLOCK);
  node.validate(fd);
  check(sqfs_block_processor_begin_file(processor, &node.inode, nullptr, 0));
  std::array<char, inputChunk> buffer;
  for (off_t left = node.st.st_size; left > 0;) {
    auto n =
        ::read(fd.value, buffer.data(), std::min<off_t>(left, buffer.size()));
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0)
      fail(node.path);
    if (!n)
      throw std::runtime_error("Short read: " + node.path);
    check(sqfs_block_processor_append(processor, buffer.data(), n));
    left -= n;
    progress.read += n;
    progress.report(out);
  }
  node.validate(fd);
  check(sqfs_block_processor_end_file(processor));
  progress.files += node.links;
  progress.report(out);
}

void makeLink(int root, Node &node) {
  auto fd = node.open(root, O_PATH);
  node.validate(fd);
  std::array<char, 4096> target;
  const auto n = ::readlinkat(fd.value, "", target.data(), target.size());
  if (n < 0)
    fail(node.path);
  if (size_t(n) == target.size())
    throw std::length_error("Link target too long");
  node.inode = static_cast<sqfs_inode_generic_t *>(
      std::calloc(1, sizeof(*node.inode) + n));
  if (!node.inode)
    throw std::bad_alloc();
  node.inode->base.type = SQFS_INODE_SLINK;
  node.inode->data.slink.nlink = 1;
  node.inode->data.slink.target_size = n;
  std::memcpy(node.inode->extra, target.data(), n);
}

void writeTree(int root, std::deque<Node> &nodes, sqfs_file_t *out,
               sqfs_compressor_t *codec, sqfs_super_t &super,
               sqfs_id_table_t *ids) {
  super.inode_count = nodes.size();
  super.inode_table_start = out->get_size(out);
  auto meta = own(sqfs_meta_writer_create(out, codec, 0));
  auto dirs =
      own(sqfs_meta_writer_create(out, codec, SQFS_META_WRITER_KEEP_IN_MEMORY));
  auto writer = own(sqfs_dir_writer_create(dirs.get(), 0));
  auto serialize = [&](Node &node) {
    auto &base = node.inode->base;
    base.inode_number = node.number;
    base.mode = node.st.st_mode;
    base.mod_time = std::clamp<time_t>(node.st.st_mtime, 0, UINT32_MAX);
    check(sqfs_id_table_id_to_index(ids, node.st.st_uid, &base.uid_idx));
    check(sqfs_id_table_id_to_index(ids, node.st.st_gid, &base.gid_idx));
    sqfs_u64 start;
    sqfs_u32 offset;
    sqfs_meta_writer_get_position(meta.get(), &start, &offset);
    node.ref = (start << 16) | offset;
    check(sqfs_meta_writer_write_inode(meta.get(), node.inode));
    sqfs_free(node.inode);
    node.inode = nullptr;
  };
  // Hard links can cross subtrees. Serialize every leaf before any directory.
  for (auto &node : nodes) {
    if (S_ISDIR(node.st.st_mode))
      continue;
    if (S_ISLNK(node.st.st_mode))
      makeLink(root, node);
    if (!node.inode)
      throw std::runtime_error("Missing SquashFS inode");
    if (node.links > 1) {
      check(sqfs_inode_make_extended(node.inode));
      node.inode->data.file_ext.nlink = node.links;
    }
    serialize(node);
  }
  for (auto it = nodes.rbegin(); it != nodes.rend(); ++it) {
    Node &dir = *it;
    if (!S_ISDIR(dir.st.st_mode))
      continue;
    dir.validate(dir.open(root, O_DIRECTORY | O_PATH));
    check(sqfs_dir_writer_begin(writer.get(), 0));
    uint32_t links = 2;
    for (auto const &[name, entry] : dir.children) {
      if (S_ISDIR(entry->st.st_mode))
        ++links;
      check(sqfs_dir_writer_add_entry(writer.get(), name.c_str(), entry->number,
                                      entry->ref, entry->st.st_mode));
    }
    check(sqfs_dir_writer_end(writer.get()));
    dir.inode =
        sqfs_dir_writer_create_inode(writer.get(), 0, UINT32_MAX, dir.parent);
    if (!dir.inode)
      throw std::bad_alloc();
    if (dir.inode->base.type == SQFS_INODE_DIR)
      dir.inode->data.dir.nlink = links;
    else
      dir.inode->data.dir_ext.nlink = links;
    serialize(dir);
  }
  check(sqfs_meta_writer_flush(meta.get()));
  check(sqfs_meta_writer_flush(dirs.get()));
  super.root_inode_ref = nodes.front().ref;
  super.directory_table_start = out->get_size(out);
  check(sqfs_meta_write_write_to_file(dirs.get()));
}
} // namespace

void buildSquash(char const *source, char const *stagingFile, const SquashSettings &settings) {
  // Only the supervising CLI publishes an image. On cancellation it stops
  // this process, waits for exit, then unlinks the private staging file.
  Descriptor target(
      ::open(stagingFile, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK),
      stagingFile);
  const auto st = target.info();
  if (!S_ISREG(st.st_mode) || st.st_uid != ::geteuid() || st.st_size ||
      st.st_nlink != 1)
    throw std::invalid_argument("Expected an empty private staging file");
  Descriptor root(
      ::open(source, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC), source);
  Progress progress;
  progress.phase("scanning");
  std::deque<Node> nodes;
  nodes.emplace_back(".", root.info(), 1, 0);
  scan(root.value, nodes, progress);

  auto fdPath = "/proc/self/fd/" + std::to_string(target.value);
  auto out = own(sqfs_open_file(fdPath.c_str(), SQFS_FILE_OPEN_OVERWRITE));
  sqfs_super_t super{};
  if (!settings.valid()) throw std::invalid_argument("Invalid SquashFS compression settings");
  const auto blockSize = static_cast<sqfs_u32>(settings.blockKiB * 1024);
  const auto name = settings.codec.toStdString();
  SQFS_COMPRESSOR method;
  if (name == "zstd") method = SQFS_COMP_ZSTD;
  else if (name == "gzip") method = SQFS_COMP_GZIP;
  else if (name == "lzma") method = SQFS_COMP_LZMA;
  else if (name == "xz") method = SQFS_COMP_XZ;
  else if (name == "lz4") method = SQFS_COMP_LZ4;
  else throw std::invalid_argument("Unknown SquashFS compression");
  check(sqfs_super_init(&super, blockSize, std::time(nullptr), method));
  check(sqfs_super_write(&super, out.get()));
  auto compressor = [&](int flags) {
    sqfs_compressor_config_t cfg{};
    check(sqfs_compressor_config_init(&cfg, method, blockSize, flags));
    if (method == SQFS_COMP_LZ4) {
      if (!flags && settings.level) cfg.flags |= SQFS_COMP_FLAG_LZ4_HC;
    } else {
      cfg.level = settings.level;
    }
    sqfs_compressor_t *result = nullptr;
    check(sqfs_compressor_create(&cfg, &result));
    return own(result);
  };
  auto codec = compressor(0);
  if (method == SQFS_COMP_LZ4) {
    // libsquashfs 1.3.2 can return expanded LZ4 blocks, even for a
    // four-byte ID table. Return zero to request uncompressed storage
    // as required by do_block. Worker copies inherit this callback.
    static const auto compressLz4 = codec->do_block;
    codec->do_block = [](sqfs_compressor_t *self, const sqfs_u8 *input,
                         sqfs_u32 size, sqfs_u8 *output, sqfs_u32 capacity) -> sqfs_s32 {
      const auto n = compressLz4(self, input, size, output, capacity);
      return n > 0 && static_cast<sqfs_u32>(n) >= size ? 0 : n;
    };
  }
  auto decoder = compressor(SQFS_COMP_FLAG_UNCOMPRESS);
  int options = codec->write_options(codec.get(), out.get());
  check(options);
  if (options)
    super.flags |= SQFS_FLAG_COMPRESSOR_OPTIONS;
  auto blocks = own(sqfs_block_writer_create(out.get(), 4096, 0));
  auto fragments = own(sqfs_frag_table_create(0));
  sqfs_block_processor_desc_t desc{};
  desc.size = sizeof(desc);
  desc.max_block_size = blockSize;
  desc.num_workers = 2;
  desc.max_backlog = 8;
  desc.cmp = codec.get();
  desc.uncmp = decoder.get();
  desc.wr = blocks.get();
  desc.tbl = fragments.get();
  desc.file = out.get();
  sqfs_block_processor_t *processor = nullptr;
  check(sqfs_block_processor_create_ex(&desc, &processor));
  auto data = own(processor);
  progress.phase("compressing");
  progress.report(out.get(), true);
  for (auto &node : nodes)
    if (S_ISREG(node.st.st_mode))
      writeFile(root.value, node, data.get(), out.get(), progress);
  check(sqfs_block_processor_finish(data.get()));
  data.reset();
  progress.report(out.get(), true);
  progress.phase("metadata");
  auto ids = own(sqfs_id_table_create(0));
  writeTree(root.value, nodes, out.get(), codec.get(), super, ids.get());
  check(sqfs_frag_table_write(fragments.get(), out.get(), &super, codec.get()));
  check(sqfs_id_table_write(ids.get(), out.get(), &super, codec.get()));
  super.bytes_used = out->get_size(out.get());
  check(sqfs_super_write(&super, out.get()));
  if (super.bytes_used % 4096)
    check(out->truncate(out.get(),
                        super.bytes_used + 4096 - super.bytes_used % 4096));
  if (::fsync(target.value))
    fail("Saving SquashFS image");
  progress.report(out.get(), true);
}
} // namespace image
