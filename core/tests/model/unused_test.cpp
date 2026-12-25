// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <string>

#include "document/unused.h"

using namespace aiocad;
using namespace aiocad::doc;

namespace {

using Ids = std::vector<EntityId>;

EntityId lineOn(Document& d, EntityId layer, EntityId block = 0) {
  const EntityId id = d.create("line");
  d.set(id, "layer", Ref{layer});
  d.set(id, "owner", Ref{block});
  return id;
}

}  // namespace

TEST(Unused, ANewDocumentHasNothing) {
  Document d;
  EXPECT_TRUE(unused(d).empty());
  EXPECT_EQ(purge(d, {kDefaultLayer}, "Clear out"), 0u);
}

TEST(Unused, LayersBlocksStylesAndFonts) {
  Document d;
  d.begin("content");
  const EntityId used = d.create("layer", "Used"), empty = d.create("layer", "Empty"), current = d.create("layer", "Current");
  const EntityId inBlock = d.create("layer", "In a block"), inUnused = d.create("layer", "In an unused block");
  d.set(kDocumentEntity, "current_layer", Ref{current});
  lineOn(d, used);
  // A block used in a block that is used; one used only by one that isn't.
  const EntityId inner = d.create("block", "Inner"), outer = d.create("block", "Outer");
  const EntityId lone = d.create("block", "Lone"), deep = d.create("block", "Deep");
  lineOn(d, inBlock, inner);
  const auto put = [&](EntityId block, EntityId into) {
    const EntityId id = d.create("insert");
    d.set(id, "block", Ref{block});
    d.set(id, "layer", Ref{kDefaultLayer});
    d.set(id, "owner", Ref{into});
    return id;
  };
  put(inner, outer);
  const EntityId insert = put(outer, 0);
  put(deep, lone);
  const EntityId a = lineOn(d, inUnused, deep), b = lineOn(d, inUnused, deep);
  const EntityId group = d.create("group");
  d.set(group, "members", Refs{a, b});
  const EntityId style = d.create("dim_style", "Mine"), idle = d.create("dim_style", "Idle");
  const std::string media(64, 'a'), other(64, 'b');
  const EntityId font = d.create("font", "Mine"), noFont = d.create("font", "Idle");
  d.set(font, "media", media);
  d.set(noFont, "media", other);
  d.set(style, "dim_font", media);  // used through the style
  d.set(idle, "dim_font", other);
  const EntityId dim = d.create("dimension");
  d.set(dim, "style", Ref{style});
  d.set(dim, "layer", Ref{used});
  d.commit();

  EXPECT_EQ(unused(d), (Ids{empty, inUnused, lone, deep, idle, noFont}));
  const uint64_t before = d.revision();
  // A layer needed by a block that wasn't chosen stays, and what is used isn't touched.
  EXPECT_EQ(purge(d, {empty, inUnused, used, outer}, "Clear out"), 1u);
  EXPECT_EQ(unused(d), (Ids{inUnused, lone, deep, idle, noFont}));
  EXPECT_EQ(purge(d, unused(d), "Clear out"), 5u);
  EXPECT_TRUE(unused(d).empty());
  EXPECT_FALSE(d.get(a) || d.get(group) || d.get(inUnused));
  EXPECT_TRUE(d.get(inner) && d.get(insert) && d.get(inBlock) && d.get(font));
  EXPECT_EQ(d.undoLabel(), "Clear out");
  EXPECT_EQ(d.revision(), before + 2);
  d.undo();
  EXPECT_TRUE(d.get(a) && d.get(group) && d.get(deep));
}

TEST(Unused, WhatKeptDxfDataNamesStays) {
  Document d;
  d.begin("content");
  const EntityId named = d.create("block", "Tag"), other = d.create("block", "Other");
  const EntityId paper = d.create("block", "*Paper_Space0");
  lineOn(d, d.create("layer", "Frame"), paper);
  const EntityId raw = d.create("dxf_raw");
  d.set(raw, "record", std::string("INSERT"));
  d.set(raw, "data", std::string("0\r\nINSERT\r\n2\r\nTAG\r\n"));
  d.commit();
  EXPECT_EQ(unused(d), Ids{other});
  EXPECT_TRUE(d.get(named).has_value());
}

TEST(Unused, ALockedLayerKeepsItsBlock) {
  Document d;
  d.begin("content");
  const EntityId layer = d.create("layer", "Locked");
  const EntityId block = d.create("block", "Kept");
  lineOn(d, layer, block);
  d.set(layer, "locked", true);
  d.commit();
  EXPECT_TRUE(unused(d).empty());
}
