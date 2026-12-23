// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#import "PPPacks.h"

#import "PPMap.h"

#include <memory>
#include <functional>
#include <string>
#include <vector>

#include "PPPackStore.h"

NSString* const PPPackProblemsKey = @"PPPackProblems";

static NSString* Str(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()]; }

@interface PPPackInfo ()
- (instancetype)initWithEntry:(const pippin::PackEntry&)entry;
- (const pippin::PackEntry&)entry;
@end

@implementation PPPackInfo {
  pippin::PackEntry _entry;
}

- (instancetype)initWithEntry:(const pippin::PackEntry&)entry {
  self = [super init];
  if (self == nil) return nil;
  _entry = entry;
  _identifier = Str(entry.id);
  _name = Str(entry.name);
  _url = entry.dir.empty() ? nil : [NSURL fileURLWithPath:Str(entry.dir) isDirectory:YES];
  _isBundled = entry.bundled;
  return self;
}

- (const pippin::PackEntry&)entry {
  return _entry;
}

@end

@implementation PPPackStore {
  std::unique_ptr<pippin::PackStore> _store;
}

- (instancetype)initWithDirectoryURL:(NSURL*)directoryURL bundledURL:(nullable NSURL*)bundledURL {
  self = [super init];
  if (self == nil) return nil;
  _store = std::make_unique<pippin::PackStore>(directoryURL.fileSystemRepresentation ?: "",
                                               bundledURL.fileSystemRepresentation ?: "");
  return self;
}

- (PPPackInfo*)bundledPack {
  return [[PPPackInfo alloc] initWithEntry:_store->Bundled()];
}

- (NSArray<PPPackInfo*>*)installedPacks {
  NSMutableArray<PPPackInfo*>* out = [NSMutableArray array];
  for (const auto& entry : _store->Installed())
    [out addObject:[[PPPackInfo alloc] initWithEntry:entry]];
  return [out copy];
}

- (PPPackInfo*)activePack {
  return [[PPPackInfo alloc] initWithEntry:_store->Active()];
}

- (BOOL)setActivePackIdentifier:(NSString*)identifier error:(NSError**)error {
  const fv::Status s = _store->SetActive(identifier.UTF8String ?: "");
  if (s.ok()) return YES;
  if (error) {
    *error = [NSError errorWithDomain:PPErrorDomain
                                 code:PPErrorPackSwitchFailed
                             userInfo:@{NSLocalizedDescriptionKey : Str(s.message)}];
  }
  return NO;
}

- (nullable PPPackInfo*)importPackAtURL:(NSURL*)zipURL
                               progress:(BOOL (^_Nullable)(double))progress
                                  error:(NSError**)error {
  pippin::PackEntry entry;
  std::vector<std::string> problems;
  std::function<bool(double)> report;
  if (progress) report = [progress](double f) { return progress(f) == YES; };
  const fv::Status s =
      _store->Import(zipURL.fileSystemRepresentation ?: "", &entry, &problems, report);
  if (s.ok()) return [[PPPackInfo alloc] initWithEntry:entry];
  if (error) {
    NSMutableArray<NSString*>* list = [NSMutableArray array];
    for (const auto& p : problems) [list addObject:Str(p)];
    const bool cancelled = s.code == fv::kInterrupted;
    *error = [NSError errorWithDomain:cancelled ? NSCocoaErrorDomain : PPErrorDomain
                                 code:cancelled ? NSUserCancelledError : PPErrorPackImportFailed
                             userInfo:@{
                               NSLocalizedDescriptionKey : Str(s.message),
                               PPPackProblemsKey : [list copy],
                             }];
  }
  return nil;
}

- (BOOL)removePackIdentifier:(NSString*)identifier error:(NSError**)error {
  const fv::Status s = _store->Remove(identifier.UTF8String ?: "");
  if (s.ok()) return YES;
  if (error) {
    *error = [NSError errorWithDomain:PPErrorDomain
                                 code:PPErrorPackRemoveFailed
                             userInfo:@{NSLocalizedDescriptionKey : Str(s.message)}];
  }
  return NO;
}

+ (NSURL*)dataDirectoryForPack:(PPPackInfo*)pack documentsURL:(NSURL*)documentsURL {
  const std::string dir =
      pippin::PackStore::DataDir([pack entry], documentsURL.fileSystemRepresentation ?: "");
  return [NSURL fileURLWithPath:Str(dir) isDirectory:YES];
}

@end
