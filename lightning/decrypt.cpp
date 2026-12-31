/*
 * Copyright (C) 2016 The Android Open Source Project
 * Copyright (C) 2026 LightningOS
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "decrypt.h"

#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/fs.h>
#include <linux/fscrypt.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include <aidl/android/hardware/gatekeeper/IGatekeeper.h>
#include <aidl/android/hardware/security/keymint/ErrorCode.h>
#include <aidl/android/hardware/security/keymint/IKeyMintDevice.h>
#include <aidl/android/hardware/security/sharedsecret/ISharedSecret.h>
#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android-base/unique_fd.h>
#include <android/binder_manager.h>
#include <libdm/dm.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/sha.h>

#include "app.h"
#include "install/snapshot_utils.h"
#include "recovery_utils/roots.h"

namespace km = aidl::android::hardware::security::keymint;
using aidl::android::hardware::gatekeeper::GatekeeperVerifyResponse;
using aidl::android::hardware::gatekeeper::IGatekeeper;
using aidl::android::hardware::security::sharedsecret::ISharedSecret;
using android::base::StringPrintf;

namespace lightning {

namespace {

constexpr const char* kVendor = "/vendor/real";
constexpr const char* kServices = "sys.recovery.keys";
constexpr const char* kDatabases = "/tmp/keys";
constexpr const char* kSpDirectory = "/data/system_de/0/spblob/";
constexpr size_t kNonce = 12;
constexpr size_t kTag = 16;
constexpr int kUser = 0;

std::string g_key_error;
std::optional<std::string> g_protector;
std::string g_storage_key;
std::vector<std::string> g_file_keys;

std::optional<std::string> Read(const std::string& path) {
  std::string content;
  if (!android::base::ReadFileToString(path, &content)) return std::nullopt;
  return content;
}

std::vector<uint8_t> Bytes(const std::string& data) {
  return { data.begin(), data.end() };
}

std::string Text(const std::vector<uint8_t>& data) {
  return { data.begin(), data.end() };
}

std::string Hash(const std::string& personalization, const std::string& message) {
  std::string input = personalization;
  input.resize(SHA512_CBLOCK);
  input += message;
  std::string digest(SHA512_DIGEST_LENGTH, '\0');
  SHA512(reinterpret_cast<const uint8_t*>(input.data()), input.size(),
         reinterpret_cast<uint8_t*>(digest.data()));
  return digest;
}

std::optional<std::string> AesGcmDecrypt(const std::string& key, const std::string& data) {
  if (key.size() < 32 || data.size() < kNonce + kTag) return std::nullopt;
  std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),
                                                                      EVP_CIPHER_CTX_free);
  auto in = reinterpret_cast<const uint8_t*>(data.data());
  std::string plain(data.size() - kNonce - kTag, '\0');
  std::string tag = data.substr(data.size() - kTag);
  uint8_t rest[16];
  int size = 0;
  if (!ctx ||
      !EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr,
                          reinterpret_cast<const uint8_t*>(key.data()), in) ||
      !EVP_DecryptUpdate(ctx.get(), reinterpret_cast<uint8_t*>(plain.data()), &size, in + kNonce,
                         plain.size()) ||
      !EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG, kTag, tag.data()) ||
      EVP_DecryptFinal_ex(ctx.get(), rest, &size) != 1) {
    return std::nullopt;
  }
  return plain;
}

template <class T>
std::shared_ptr<T> Service() {
  std::string name = std::string(T::descriptor) + "/default";
  for (int i = 0; i < 100; ++i) {
    auto service = T::fromBinder(ndk::SpAIBinder(AServiceManager_checkService(name.c_str())));
    if (service) return service;
    usleep(100 * 1000);
  }
  LOG(ERROR) << name << " did not start";
  return nullptr;
}

std::optional<std::string> KeyMintDecrypt(const std::string& blob,
                                          std::vector<km::KeyParameter> params,
                                          const std::string& data,
                                          const std::optional<km::HardwareAuthToken>& token) {
  auto keymint = Service<km::IKeyMintDevice>();
  if (!keymint || data.size() < kNonce + kTag) return std::nullopt;
  params.push_back({ km::Tag::BLOCK_MODE, km::KeyParameterValue::make<km::KeyParameterValue::blockMode>(
                                              km::BlockMode::GCM) });
  params.push_back({ km::Tag::PADDING, km::KeyParameterValue::make<km::KeyParameterValue::paddingMode>(
                                           km::PaddingMode::NONE) });
  params.push_back({ km::Tag::MAC_LENGTH,
                     km::KeyParameterValue::make<km::KeyParameterValue::integer>(kTag * 8) });
  params.push_back({ km::Tag::NONCE, km::KeyParameterValue::make<km::KeyParameterValue::blob>(
                                         Bytes(data.substr(0, kNonce))) });
  km::BeginResult begin;
  std::vector<uint8_t> output;
  auto status = keymint->begin(km::KeyPurpose::DECRYPT, Bytes(blob), params, token, &begin);
  if (status.isOk()) {
    status = begin.operation->finish(Bytes(data.substr(kNonce)), std::nullopt, token, std::nullopt,
                                     std::nullopt, &output);
  }
  if (status.isOk()) return Text(output);
  int code = status.getServiceSpecificError();
  LOG(ERROR) << "KeyMint refused a key: " << status.getDescription();
  if (code == static_cast<int>(km::ErrorCode::KEY_REQUIRES_UPGRADE)) {
    g_key_error =
        "The installed system needs its keys upgraded for this recovery. Recovery never changes "
        "keys. Boot the system once, or use a recovery from the same build.";
  }
  return std::nullopt;
}

std::optional<std::string> RetrieveKey(const std::string& dir, const std::string& secret) {
  auto version = Read(dir + "/version");
  auto encrypted = Read(dir + "/encrypted_key");
  if (!version || *version != "1" || !encrypted) return std::nullopt;
  std::string app_id = secret;
  if (auto random = Read(dir + "/secdiscardable")) {
    app_id = Hash("Android secdiscardable SHA512", *random) + secret;
  }
  if (!secret.empty()) {
    return AesGcmDecrypt(Hash("Android key wrapping key generation SHA512", app_id), *encrypted);
  }
  for (const char* name : { "/keymaster_key_blob", "/keymaster_key_blob_upgraded" }) {
    auto blob = Read(dir + name);
    if (!blob) continue;
    std::vector<km::KeyParameter> params{
      { km::Tag::APPLICATION_ID,
        km::KeyParameterValue::make<km::KeyParameterValue::blob>(Bytes(app_id)) }
    };
    if (auto key = KeyMintDecrypt(*blob, params, *encrypted, std::nullopt)) return key;
  }
  return std::nullopt;
}

bool AddFileKey(const std::optional<std::string>& key) {
  if (!key || key->empty() || key->size() > FSCRYPT_MAX_KEY_SIZE) return false;
  std::vector<uint8_t> buffer(sizeof(fscrypt_add_key_arg) + key->size());
  auto arg = reinterpret_cast<fscrypt_add_key_arg*>(buffer.data());
  arg->key_spec.type = FSCRYPT_KEY_SPEC_TYPE_IDENTIFIER;
  arg->raw_size = key->size();
  memcpy(arg->raw, key->data(), key->size());
  android::base::unique_fd fd(open("/data", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (fd == -1 || ioctl(fd, FS_IOC_ADD_ENCRYPTION_KEY, arg) != 0) {
    PLOG(ERROR) << "Failed to add a file key";
    return false;
  }
  if (std::find(g_file_keys.begin(), g_file_keys.end(), *key) == g_file_keys.end()) {
    g_file_keys.push_back(*key);
  }
  return true;
}

std::string MountMapped(bool writable) {
  auto volume = volume_for_mount_point("/data");
  uint64_t bytes = 0;
  android::base::unique_fd fd(open(volume->blk_device.c_str(), O_RDONLY | O_CLOEXEC));
  if (fd == -1 || ioctl(fd, BLKGETSIZE64, &bytes) != 0) return "Could not read the data partition.";
  auto& dm = android::dm::DeviceMapper::Instance();
  std::string path;
  if (dm.GetState("userdata") == android::dm::DmDeviceState::INVALID) {
    auto target = std::make_unique<android::dm::DmTargetDefaultKey>(
        0, (bytes / 512) & ~7ULL, "aes-xts-plain64", g_storage_key, volume->blk_device, 0);
    target->SetSetDun();
    android::dm::DmTable table;
    table.AddTarget(std::move(target));
    table.set_readonly(!writable);
    if (!dm.CreateDevice("userdata", table, &path, std::chrono::seconds(5))) {
      return "Could not map the data partition.";
    }
  } else if (!dm.GetDmDevicePathByName("userdata", &path)) {
    return "Could not map the data partition.";
  }
  if (mount(path.c_str(), "/data", volume->fs_type.c_str(),
            MS_NOSUID | MS_NODEV | MS_NOATIME | (writable ? 0 : MS_RDONLY),
            writable ? "inlinecrypt" : "inlinecrypt,norecovery") != 0) {
    PLOG(ERROR) << "Failed to mount " << path;
    return "Could not mount the data partition.";
  }
  return "";
}

std::string MountMetadataEncrypted() {
  auto volume = volume_for_mount_point("/data");
  if (!volume || volume->metadata_key_dir.empty() ||
      !volume->metadata_encryption_options.empty() ||
      android::base::GetIntProperty("ro.product.first_api_level", 0) <= 29) {
    return "This kind of storage encryption is not supported.";
  }
  if (ensure_path_mounted(volume->metadata_key_dir) != 0) return "Could not read /metadata.";
  auto key = RetrieveKey(volume->metadata_key_dir + "/key", "");
  if (!key) return "Could not unwrap the storage key.";
  g_storage_key.clear();
  g_file_keys.clear();
  for (unsigned char c : *key) g_storage_key += StringPrintf("%02x", c);
  return MountMapped(false);
}

bool ShareSecret() {
  auto secret = Service<ISharedSecret>();
  if (!secret) return false;
  aidl::android::hardware::security::sharedsecret::SharedSecretParameters params;
  std::vector<uint8_t> check;
  return secret->getSharedSecretParameters(&params).isOk() &&
         secret->computeSharedSecret({ params }, &check).isOk();
}

std::optional<std::string> Query(const std::string& database, const std::string& sql) {
  std::unique_ptr<void, int (*)(void*)> library(
      dlopen((std::string(kVendor) + "/lib64/libsqlite.so").c_str(), RTLD_NOW | RTLD_LOCAL),
      dlclose);
  void* lib = library.get();
  if (!lib) {
    LOG(ERROR) << dlerror();
    return std::nullopt;
  }
  auto open_db = reinterpret_cast<int (*)(const char*, void**, int, const char*)>(
      dlsym(lib, "sqlite3_open_v2"));
  auto prepare = reinterpret_cast<int (*)(void*, const char*, int, void**, const char**)>(
      dlsym(lib, "sqlite3_prepare_v2"));
  auto step = reinterpret_cast<int (*)(void*)>(dlsym(lib, "sqlite3_step"));
  auto blob = reinterpret_cast<const void* (*)(void*, int)>(dlsym(lib, "sqlite3_column_blob"));
  auto size = reinterpret_cast<int (*)(void*, int)>(dlsym(lib, "sqlite3_column_bytes"));
  auto finalize = reinterpret_cast<int (*)(void*)>(dlsym(lib, "sqlite3_finalize"));
  auto close_db = reinterpret_cast<int (*)(void*)>(dlsym(lib, "sqlite3_close"));

  mkdir(kDatabases, 0700);
  std::string copy = std::string(kDatabases) + "/db";
  std::error_code ec;
  for (const char* suffix : { "", "-wal", "-journal" }) {
    std::filesystem::remove(copy + suffix, ec);
    std::filesystem::copy_file(database + suffix, copy + suffix, ec);
  }
  std::filesystem::remove(copy + "-shm", ec);

  std::optional<std::string> result;
  void* db = nullptr;
  void* statement = nullptr;
  constexpr int kReadWrite = 2;
  constexpr int kRow = 100;
  if (open_db(copy.c_str(), &db, kReadWrite, nullptr) == 0 &&
      prepare(db, sql.c_str(), -1, &statement, nullptr) == 0 && step(statement) == kRow) {
    auto data = static_cast<const char*>(blob(statement, 0));
    result = std::string(data ? data : "", size(statement, 0));
  }
  finalize(statement);
  close_db(db);
  std::filesystem::remove_all(kDatabases, ec);
  return result;
}

std::optional<std::string> Setting(const std::string& name) {
  return Query("/data/system/locksettings.db",
               StringPrintf("SELECT value FROM locksettings WHERE name='%s' AND user=%d",
                            name.c_str(), kUser));
}

struct PasswordData {
  int type = kCredentialNone;
  int log_n = 0;
  int log_r = 0;
  int log_p = 0;
  std::string salt;
  std::string handle;

  bool Parse(const std::string& data) {
    size_t at = 0;
    auto number = [&](size_t bytes, uint32_t* value) {
      if (data.size() - at < bytes) return false;
      *value = 0;
      for (size_t i = 0; i < bytes; ++i) *value = *value << 8 | static_cast<uint8_t>(data[at++]);
      return true;
    };
    auto block = [&](std::string* out) {
      uint32_t length;
      if (!number(4, &length) || data.size() - at < length) return false;
      *out = data.substr(at, length);
      at += length;
      return true;
    };
    uint32_t raw_type, n, r, p;
    if (!number(4, &raw_type) || !number(1, &n) || !number(1, &r) || !number(1, &p) ||
        !block(&salt) || !block(&handle) || n > 20 || r > 8 || p > 8) {
      return false;
    }
    type = static_cast<int16_t>(raw_type);
    log_n = n;
    log_r = r;
    log_p = p;
    return true;
  }
};

std::string Stretch(const std::string& credential, const PasswordData* data) {
  std::string out(32, '\0');
  if (!data) {
    credential.copy(out.data(), out.size());
    return out;
  }
  if (!EVP_PBE_scrypt(credential.data(), credential.size(),
                      reinterpret_cast<const uint8_t*>(data->salt.data()), data->salt.size(),
                      1ULL << data->log_n, 1ULL << data->log_r, 1ULL << data->log_p,
                      256 * 1024 * 1024, reinterpret_cast<uint8_t*>(out.data()), out.size())) {
    return "";
  }
  return out;
}

std::string DeriveFileSecret(int version, const std::string& password) {
  const std::string label = "fbe-key";
  if (version < 3) return Hash(label, password);
  const std::string context = "android-synthetic-password-personalization-context";
  auto big = [](uint32_t value) {
    return std::string{ static_cast<char>(value >> 24), static_cast<char>(value >> 16),
                        static_cast<char>(value >> 8), static_cast<char>(value) };
  };
  std::string input =
      big(1) + label + '\0' + context + big(context.size() * 8) + big(32 * 8);
  uint8_t mac[EVP_MAX_MD_SIZE];
  unsigned size = 0;
  if (!HMAC(version == 4 ? EVP_sha512() : EVP_sha256(), password.data(), password.size(),
            reinterpret_cast<const uint8_t*>(input.data()), input.size(), mac, &size)) {
    return "";
  }
  return std::string(reinterpret_cast<char*>(mac), 32);
}

std::string ProtectorName(std::string* path) {
  auto value = Setting("sp-handle");
  int64_t handle = 0;
  if (!value || !android::base::ParseInt(*value, &handle) || handle == 0) return "";
  *path = kSpDirectory + StringPrintf("%016" PRIx64, static_cast<uint64_t>(handle));
  return StringPrintf("synthetic_password_%" PRIx64, static_cast<uint64_t>(handle));
}

}  // namespace

bool DecryptSupported() {
  return android::base::GetBoolProperty("ro.recovery.decrypt", false);
}

std::string MountData() {
  g_key_error.clear();
  if (!logical_partitions_mapped() && !CreateSnapshotPartitions()) {
    return "Could not map the system partitions.";
  }
  map_logical_partitions();
  mkdir(kVendor, 0755);
  if (!MountedAt(kVendor) && ensure_path_mounted_at("/vendor", kVendor) != 0) {
    return "Could not mount vendor. The key services live there.";
  }
  if (std::unique_ptr<DIR, int (*)(DIR*)> vendor{ opendir(kVendor), closedir }) {
    while (dirent* entry = readdir(vendor.get())) {
      if (entry->d_type == DT_DIR) mkdir((std::string("/vendor/") + entry->d_name).c_str(), 0755);
    }
  }
  android::base::SetProperty(kServices, "1");
  if (!Service<km::IKeyMintDevice>() || !Service<IGatekeeper>() || !ShareSecret()) {
    return "The key services did not start. Check the recovery log.";
  }
  if (!MountedAt("/data")) {
    std::string error = MountMetadataEncrypted();
    if (!error.empty()) return g_key_error.empty() ? error : g_key_error;
  }
  if (!AddFileKey(RetrieveKey("/data/unencrypted/key", "")) ||
      !AddFileKey(RetrieveKey(StringPrintf("/data/misc/vold/user_keys/de/%d", kUser), ""))) {
    return g_key_error.empty() ? "Could not load the device keys." : g_key_error;
  }
  return "";
}

std::string ReadScreenLock(ScreenLock* lock) {
  std::string path;
  if (ProtectorName(&path).empty()) return "Could not find the screen lock data.";
  if (access((path + ".weaver").c_str(), F_OK) == 0) {
    return "This screen lock uses Weaver, which recovery does not support.";
  }
  PasswordData data;
  if (auto content = Read(path + ".pwd")) {
    if (!data.Parse(*content)) return "Could not read the screen lock data.";
  }
  lock->type = data.type;
  auto size = Setting("lock_pattern_size");
  if (!size || !android::base::ParseInt(*size, &lock->pattern_size, 3, 6)) lock->pattern_size = 3;
  return "";
}

std::string UnlockUser(const std::string& credential) {
  g_key_error.clear();
  std::string path;
  std::string alias = ProtectorName(&path);
  auto blob = Read(path + ".spblob");
  auto random = Read(path + ".secdis");
  if (alias.empty() || !blob || blob->size() < 2 || !random ||
      access((path + ".weaver").c_str(), F_OK) == 0) {
    return "Could not read the screen lock data.";
  }
  int version = (*blob)[0];
  if (version < 2 || version > 4 || (*blob)[1] != 0) return "Unknown screen lock format.";

  PasswordData data;
  auto content = Read(path + ".pwd");
  if (content && !data.Parse(*content)) return "Could not read the screen lock data.";
  std::string password = data.type == kCredentialNone ? "default-password" : credential;
  std::string stretched = Stretch(password, content ? &data : nullptr);
  if (stretched.empty()) return "Could not process the screen lock.";

  auto id = Query("/data/misc/keystore/persistent.sqlite",
                  "SELECT id FROM keyentry WHERE CAST(alias AS TEXT)='" + alias +
                      "' AND namespace=103 AND domain=2 AND state=1");
  std::optional<std::string> key;
  if (id) {
    key = Query("/data/misc/keystore/persistent.sqlite",
                "SELECT blob FROM blobentry WHERE keyentryid=" + std::to_string(atoll(id->c_str())) +
                    " AND subcomponent_type=0 ORDER BY id DESC LIMIT 1");
  }
  if (!key) return "Could not find the screen lock key.";

  std::optional<km::HardwareAuthToken> token;
  if (!data.handle.empty()) {
    auto gatekeeper = Service<IGatekeeper>();
    if (!gatekeeper) return "Gatekeeper is not running.";
    GatekeeperVerifyResponse response;
    auto status =
        gatekeeper->verify(100000 + kUser, 0, Bytes(data.handle),
                           Bytes(Hash("user-gk-authentication", stretched)), &response);
    int code = status.isOk() ? response.statusCode : status.getServiceSpecificError();
    if (code == IGatekeeper::ERROR_RETRY_TIMEOUT) {
      return response.timeoutMs > 0
                 ? StringPrintf("Too many attempts. Wait %d seconds.", response.timeoutMs / 1000 + 1)
                 : "Too many attempts. Wait before trying again.";
    }
    if (!status.isOk() || code < IGatekeeper::STATUS_OK) return "Wrong screen lock.";
    token = response.hardwareAuthToken;
  }

  auto inner = KeyMintDecrypt(*key, {}, blob->substr(2), token);
  if (!inner) return g_key_error.empty() ? "The screen lock key did not open." : g_key_error;
  auto synthetic = AesGcmDecrypt(
      Hash("application-id", stretched + Hash("secdiscardable-transform", *random)), *inner);
  if (!synthetic) return "Wrong screen lock.";
  std::string secret = DeriveFileSecret(version, *synthetic);

  std::string base = StringPrintf("/data/misc/vold/user_keys/ce/%d", kUser);
  std::vector<std::string> directories;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
    directories.push_back(it->path());
  }
  std::sort(directories.rbegin(), directories.rend());
  std::stable_partition(directories.begin(), directories.end(), [](const std::string& dir) {
    return dir.ends_with("/current");
  });
  for (const auto& dir : directories) {
    auto file_key = RetrieveKey(dir, secret);
    if (!file_key) file_key = RetrieveKey(dir, "");
    if (AddFileKey(file_key)) return "";
  }
  return g_key_error.empty() ? "Could not open the storage key." : g_key_error;
}

bool CanAllowChanges() {
  return !g_storage_key.empty() && MountedAt("/data");
}

std::string AllowChanges(bool allow) {
  std::error_code ec;
  if (allow && (access("/metadata/vold/checkpoint", F_OK) == 0 ||
                (std::filesystem::exists("/metadata/ota/snapshots", ec) &&
                 !std::filesystem::is_empty("/metadata/ota/snapshots", ec)))) {
    return "An update is still finishing. Start Android once, then try again.";
  }
  sync();
  if (umount("/data") != 0) {
    PLOG(ERROR) << "Failed to unmount /data";
    return "Internal storage is in use. Reboot recovery and try again.";
  }
  auto& dm = android::dm::DeviceMapper::Instance();
  std::string error =
      dm.DeleteDevice("userdata") ? MountMapped(allow) : "Could not release the data partition.";
  if (!error.empty()) {
    dm.DeleteDevice("userdata");
    if (!MountMapped(false).empty()) return error;
  }
  const auto keys = g_file_keys;
  for (const auto& key : keys) {
    if (!AddFileKey(key)) return "Could not load the storage keys again. Reboot recovery.";
  }
  return error;
}

void StopKeyServices() {
  android::base::SetProperty(kServices, "0");
}

void ReleaseKeyServices() {
  android::base::SetProperty(kServices, "release");
}

}  // namespace lightning
