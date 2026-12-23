// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * PPPacks.h — the data packs Pippin can open and which one is active.
 *
 * Wraps `pippin::PackStore` (PPPackStore.h). Not tied to any queue.
 */

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// `userInfo` key of an import error: the failed checks, as `NSArray<NSString *>`.
FOUNDATION_EXPORT NSString *const PPPackProblemsKey;

/// One pack: the bundled one or one installed in the store.
NS_SWIFT_SENDABLE
@interface PPPackInfo : NSObject

- (instancetype)init NS_UNAVAILABLE;

/// The manifest's id; "bundled" for a bundled pack without a manifest.
@property(nonatomic, readonly, copy) NSString *identifier;
@property(nonatomic, readonly, copy) NSString *name;
/// The pack directory; nil for a bundled pack that is missing.
@property(nonatomic, readonly, copy, nullable) NSURL *url;
@property(nonatomic, readonly) BOOL isBundled;

@end

/// Installed packs under one directory, plus the app's bundled pack.
NS_SWIFT_SENDABLE
@interface PPPackStore : NSObject

- (instancetype)init NS_UNAVAILABLE;
/// `directoryURL` holds installed packs and the active choice; `bundledURL`
/// is the app's own pack (nil when the bundle has none).
- (instancetype)initWithDirectoryURL:(NSURL *)directoryURL
                          bundledURL:(nullable NSURL *)bundledURL NS_DESIGNATED_INITIALIZER;

@property(nonatomic, readonly) PPPackInfo *bundledPack;
/// Installed packs by name.
@property(nonatomic, readonly) NSArray<PPPackInfo *> *installedPacks;
/// The chosen installed pack, else the bundled one.
@property(nonatomic, readonly) PPPackInfo *activePack;

/// Makes the pack with `identifier` active from the next launch of the map.
- (BOOL)setActivePackIdentifier:(NSString *)identifier
                          error:(NSError **)error NS_SWIFT_NAME(setActivePack(identifier:));

/// Installs the `.pippinpack` at `zipURL`, replacing an installed pack with
/// the same id; the active choice is unchanged. Slow: call off the main
/// thread. `progress` gets the fraction unpacked and returns NO to cancel,
/// which fails with NSUserCancelledError in NSCocoaErrorDomain.
/// On refusal the error's description is the reason, fit to show the rider,
/// and `PPPackProblemsKey` holds every failed check.
- (nullable PPPackInfo *)importPackAtURL:(NSURL *)zipURL
                                progress:(BOOL (^_Nullable)(double fraction))progress
                                   error:(NSError **)error
    NS_SWIFT_NAME(importPack(at:progress:));

/// Deletes an installed pack; the bundled pack becomes active if it was.
/// The bundled pack cannot be removed. The pack's routes and points stay.
- (BOOL)removePackIdentifier:(NSString *)identifier
                       error:(NSError **)error NS_SWIFT_NAME(removePack(identifier:));

/// The directory for `pack`'s routes and points under `documentsURL`:
/// `documentsURL` itself for the bundled pack, `Packs/<id>/` for others.
+ (NSURL *)dataDirectoryForPack:(PPPackInfo *)pack
                   documentsURL:(NSURL *)documentsURL NS_SWIFT_NAME(dataDirectory(for:documents:));

@end

NS_ASSUME_NONNULL_END
