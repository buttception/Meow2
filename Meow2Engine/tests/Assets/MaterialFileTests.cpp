/// @file
/// @brief Tests for material files (`.m2material`): round trips, instances, bad files (#246, T1–T3).

#include <Meow2/Assets/Material/MaterialFile.h>
#include <Meow2/Core/Id/UuidGenerator.h>

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace Meow2::Assets
{
namespace
{
/// @brief Material files by ID.
using MaterialStore = std::map<AssetId, MaterialFile>;

/// @brief A loader for resolveMaterial() over `store` (which must outlive it).
MaterialLoader loaderFor(const MaterialStore& store)
{
    return [&store](AssetId id) -> Result<MaterialFile>
    {
        const auto found = store.find(id);
        if (found == store.end())
        {
            return fail(ErrorCode::NotFound, "no such material");
        }
        return found->second;
    };
}
} // namespace

// T1: every value set survives writing and reading, and the text is the same each time.
TEST(MaterialFile, RoundTrip)
{
    UuidGenerator ids;
    MaterialFile file = newMaterial();
    file.values = MaterialParameters{.baseColor = {0.5F, 0.25F, 0.125F, 1.0F},
                                     .baseColorTexture = ids.next<IdKind::Asset>(),
                                     .metallic = 1.0F,
                                     .roughness = 0.3F,
                                     .metallicRoughnessTexture = ids.next<IdKind::Asset>(),
                                     .normalTexture = ids.next<IdKind::Asset>(),
                                     .normalScale = 2.0F,
                                     .occlusionTexture = ids.next<IdKind::Asset>(),
                                     .occlusionStrength = 0.75F,
                                     .emissive = {4.0F, 2.0F, 0.0F, 1.0F},
                                     .emissiveTexture = {},
                                     .alpha = MaterialAlpha::Mask,
                                     .alphaCutoff = 0.4F,
                                     .doubleSided = true};
    const std::string text = writeMaterial(file);
    EXPECT_NE(text.find("format = \"meow2.material\""), std::string::npos) << text;
    EXPECT_NE(text.find("alpha = \"mask\""), std::string::npos) << text;
    EXPECT_NE(text.find("emissiveTexture = \"\""), std::string::npos) << "no texture is written as \"\"";
    EXPECT_NE(text.find("normalScale = 2.0"), std::string::npos) << "whole numbers stay floats";

    const Result<MaterialFile> read = parseMaterial(text, "Brick.m2material");
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(read->overridden, file.overridden);
    EXPECT_FALSE(read->parent.isValid());
    const MaterialParameters& v = read->values;
    EXPECT_FLOAT_EQ(v.baseColor.g, 0.25F);
    EXPECT_EQ(v.baseColorTexture, file.values.baseColorTexture);
    EXPECT_FLOAT_EQ(v.roughness, 0.3F);
    EXPECT_EQ(v.normalTexture, file.values.normalTexture);
    EXPECT_FLOAT_EQ(v.emissive.r, 4.0F) << "emissive may be brighter than 1";
    EXPECT_FALSE(v.emissiveTexture.isValid());
    EXPECT_EQ(v.alpha, MaterialAlpha::Mask);
    EXPECT_TRUE(v.doubleSided);
    EXPECT_EQ(writeMaterial(*read), text) << "the same file gives the same text";
}

// T2: an instance takes its parent's values and changes only what it overrides; the defaults fill what nobody sets.
TEST(MaterialFile, InstanceOverrides)
{
    UuidGenerator ids;
    const AssetId parentId = ids.next<IdKind::Asset>();
    const AssetId instanceId = ids.next<IdKind::Asset>();
    const AssetId grandchildId = ids.next<IdKind::Asset>();
    const AssetId brick = ids.next<IdKind::Asset>();
    const AssetId moss = ids.next<IdKind::Asset>();

    MaterialStore store;
    MaterialFile parent = newMaterial();
    parent.values.baseColorTexture = brick;
    parent.values.roughness = 0.9F;
    parent.values.metallic = 0.0F;
    store[parentId] = parent;

    MaterialFile instance = newMaterialInstance(parentId);
    instance.values.roughness = 0.2F;
    setOverridden(instance, MaterialParam::Roughness, true);
    instance.values.baseColorTexture = moss;
    setOverridden(instance, MaterialParam::BaseColorTexture, true);
    instance.values.metallic = 1.0F; // not overridden: must be ignored
    store[instanceId] = instance;

    // Only the overrides are written, after the parent.
    const std::string text = writeMaterial(instance);
    EXPECT_NE(text.find("parent = \""), std::string::npos) << text;
    EXPECT_EQ(text.find("metallic"), std::string::npos) << "an inherited value isn't written";
    const Result<MaterialFile> read = parseMaterial(text, "Mossy.m2material");
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(read->parent, parentId);
    EXPECT_TRUE(isOverridden(*read, MaterialParam::Roughness));
    EXPECT_FALSE(isOverridden(*read, MaterialParam::Metallic));

    const Result<MaterialParameters> resolved = resolveMaterial(instanceId, loaderFor(store));
    ASSERT_TRUE(resolved) << resolved.error().message;
    EXPECT_FLOAT_EQ(resolved->roughness, 0.2F) << "the instance's own";
    EXPECT_EQ(resolved->baseColorTexture, moss);
    EXPECT_FLOAT_EQ(resolved->metallic, 0.0F) << "the parent's";
    EXPECT_FLOAT_EQ(resolved->normalScale, 1.0F) << "the default";

    // An instance of an instance; editing the root shows through both.
    MaterialFile grandchild = newMaterialInstance(instanceId);
    grandchild.values.doubleSided = true;
    setOverridden(grandchild, MaterialParam::DoubleSided, true);
    store[grandchildId] = grandchild;
    store[parentId].values.metallic = 0.5F;
    const Result<MaterialParameters> deep = resolveMaterial(grandchildId, loaderFor(store));
    ASSERT_TRUE(deep);
    EXPECT_TRUE(deep->doubleSided);
    EXPECT_FLOAT_EQ(deep->roughness, 0.2F);
    EXPECT_FLOAT_EQ(deep->metallic, 0.5F);
}

// T3: broken files and parent chains are refused with a message, never an assert.
TEST(MaterialFile, BadFiles)
{
    const auto refused = [](std::string_view text, std::string_view expected)
    {
        const Result<MaterialFile> read = parseMaterial(text, "Bad.m2material");
        EXPECT_FALSE(read) << text;
        if (!read)
        {
            EXPECT_NE(read.error().message.find(expected), std::string::npos) << read.error().message;
            EXPECT_NE(read.error().message.find("Bad.m2material"), std::string::npos) << "names the file";
        }
    };
    refused("format = \"meow2.scene\"\nversion = 1\n", "not a material");
    refused("format = \"meow2.material\"\nversion = 2\n", "version 2");
    refused("format = \"meow2.material\"\nversion = 1\n[values]\nshininess = 3.0\n", "shininess");
    refused("format = \"meow2.material\"\nversion = 1\n[values]\nroughness = \"rough\"\n", "roughness");
    refused("format = \"meow2.material\"\nversion = 1\n[values]\nroughness = 1.5\n", "0 to 1");
    refused("format = \"meow2.material\"\nversion = 1\n[values]\nbaseColor = [1.0, 1.0]\n", "baseColor");
    refused("format = \"meow2.material\"\nversion = 1\n[values]\nalpha = \"glass\"\n", "alpha");
    refused("format = \"meow2.material\"\nversion = 1\n[values]\nnormalTexture = \"nope\"\n", "normalTexture");
    refused("format = \"meow2.material\"\nversion = 1\nparent = 7\n", "parent");
    refused("format = \"meow2.material\"\nversion = 1\ncolour = 1\n", "unknown key");
    refused("this isn't toml [", "Bad.m2material");

    // Parent chains: a loop, and a missing parent.
    UuidGenerator ids;
    const AssetId a = ids.next<IdKind::Asset>();
    const AssetId b = ids.next<IdKind::Asset>();
    MaterialStore store;
    store[a] = newMaterialInstance(b);
    store[b] = newMaterialInstance(a);
    const Result<MaterialParameters> loop = resolveMaterial(a, loaderFor(store));
    ASSERT_FALSE(loop);
    EXPECT_NE(loop.error().message.find("loop"), std::string::npos) << loop.error().message;
    store.erase(b);
    EXPECT_FALSE(resolveMaterial(a, loaderFor(store))) << "a missing parent";
    EXPECT_FALSE(resolveMaterial(ids.next<IdKind::Asset>(), loaderFor(store))) << "a missing material";
}
} // namespace Meow2::Assets
