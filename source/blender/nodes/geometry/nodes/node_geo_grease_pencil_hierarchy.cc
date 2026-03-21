/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include <algorithm>

#include "BKE_grease_pencil.hh"

#include "BLI_listbase.h"
#include "node_geometry_util.hh"

namespace blender::nodes::node_geo_grease_pencil_hierarchy_cc {

/*Standard geometry-node declaration*/ 
static void node_declare(NodeDeclarationBuilder &b)
{
  b.add_input<decl::Geometry>("Grease Pencil")
      .supported_type(bke::GeometryComponent::Type::GreasePencil)
      .description(
          "Grease Pencil geometry with flat layer hierarchy. "
          "Reads the following Layer domain attributes:\n"
          "- parent_id (int, required): groups layers sharing the same value under one LayerGroup\n"
          "- layer_id (int, optional): stable identity used to resolve mask_id references\n"
          "- mask_id (int, optional): layer_id of the layer that masks this one, -1 for none\n"
          "- draw_order (int, optional): draw order within a group, lower = further back\n"
          "- layer_opacity (float, optional): layer opacity, default 1.0\n"
          "- blend_mode (int, optional): layer blend mode, default 0 (Normal)\n"
          "- hide (bool, optional): layer visibility, default false");
  b.add_output<decl::Geometry>("Grease Pencil").propagate_all();
}


/*---------------------------------------------------------------*/
/* Main execution function for the node.                         */
/*---------------------------------------------------------------*/
static void node_geo_exec(GeoNodeExecParams params)
{
  using namespace bke::greasepencil;

  /* Extract the input geometry set and get a mutable grease pencil pointer. */
  GeometrySet geometry_set = params.extract_input<GeometrySet>("Grease Pencil");
  GreasePencil *gp = geometry_set.get_grease_pencil_for_write();

  /* If there's no grease pencil data, we can't do anything. */
  if (!gp) {
    params.error_message_add(NodeWarningType::Warning, "No Grease Pencil data found");
    params.set_default_remaining_outputs();
    return;
  }

  /* We will be mutating the layer/group hierarchy, so we need to ensure we're not sharing data with
   * other geometry sets. */
  bke::AttributeAccessor attr = gp->attributes();

  /* parent_id is the only required attribute. */
  /* break out if missing */
  bke::AttributeReader<int> parent_ids_reader = attr.lookup<int>("parent_id",
                                                                  bke::AttrDomain::Layer);
  if (!parent_ids_reader) {
    params.error_message_add(NodeWarningType::Warning,
                             "Missing required attribute: \"parent_id\" (Layer domain, int)");
    params.set_output("Grease Pencil", std::move(geometry_set));
    return;
  }

  /* All optional attributes fall back to safe defaults if missing. */
  VArray<int>   parent_ids  = parent_ids_reader.varray;
  VArray<int>   layer_ids   = attr.lookup_or_default<int>(
      "layer_id",   bke::AttrDomain::Layer, -1).varray;
  VArray<int>   mask_ids    = attr.lookup_or_default<int>(
      "mask_id",    bke::AttrDomain::Layer, -1).varray;
  VArray<int>   draw_orders = attr.lookup_or_default<int>(
      "draw_order", bke::AttrDomain::Layer,  0).varray;
  VArray<float> opacities   = attr.lookup_or_default<float>(
      "layer_opacity",    bke::AttrDomain::Layer, 1.0f).varray;
  VArray<int>   blend_modes = attr.lookup_or_default<int>(
      "blend_mode", bke::AttrDomain::Layer, int(GP_LAYER_BLEND_NONE)).varray;
  VArray<bool>  hidden      = attr.lookup_or_default<bool>(
      "hide",       bke::AttrDomain::Layer, false).varray;

  /* ------------------------------------------------------------------ */
  /* Snapshot all attribute values keyed by layer pointer BEFORE any     */
  /* tree mutations. move_node_into() calls reorder_layer_data() which   */
  /* reshuffles attribute storage — after the first move, attribute      */
  /* index i no longer corresponds to the layer that was at index i.     */
  /* layers_for_write() also returns a Span into a cache vector that is  */
  /* invalidated by mutations, so we copy layer pointers here too.       */
  /* ------------------------------------------------------------------ */
  struct LayerSnapshot {
    Layer   *layer;
    int      layer_id;   /* stable identity for mask resolution        */
    int      parent_id;  /* which group this layer belongs to          */
    int      mask_id;    /* layer_id of masking layer, -1 = no mask    */
    int      draw_order; /* lower value = drawn first = further back   */
    float    opacity;
    int8_t   blend_mode;
    bool     hidden;
  };

  /* We could combine the snapshot and sort steps by inserting into a sorted data structure, but
   * since we expect few layers, it's probably not worth the complexity. */
  Span<Layer *> initial_layers = gp->layers_for_write();
  const int layer_count = initial_layers.size();

  /* Debug print the initial state. */
  std::cout << "[GP Hierarchy] Layers found: " << layer_count << "\n";

  /* Build the snapshot vector. */
  Vector<LayerSnapshot> snapshots;
  snapshots.reserve(layer_count);
  for (const int i : initial_layers.index_range()) {
    snapshots.append({initial_layers[i],
                      layer_ids[i],
                      parent_ids[i],
                      mask_ids[i],
                      draw_orders[i],
                      opacities[i],
                      int8_t(blend_modes[i]),
                      hidden[i]});
    std::cout << "  Layer[" << i << "] \""
              << initial_layers[i]->name()
              << "\" layer_id="   << layer_ids[i]
              << " parent_id="    << parent_ids[i]
              << " mask_id="      << mask_ids[i]
              << " draw_order="   << draw_orders[i]
              << " opacity="      << opacities[i]
              << " blend_mode="   << blend_modes[i]
              << " hidden="       << hidden[i] << "\n";
  }
  /* initial_layers Span is now potentially stale — do not use it again. */

  /* ------------------------------------------------------------------ */
  /* Sort by draw_order so layers land in the correct position within    */
  /* their group. BLI_addtail appends to the end of the children list,  */
  /* so iterating in ascending draw_order gives bottom-to-top ordering. */
  /* stable_sort preserves original relative order for equal values.     */
  /* ------------------------------------------------------------------ */
  std::stable_sort(snapshots.begin(), snapshots.end(),
                   [](const LayerSnapshot &a, const LayerSnapshot &b) {
                     return a.draw_order < b.draw_order;
                   });

  /* ------------------------------------------------------------------ */
  /* Create one LayerGroup per unique parent_id.                         */
  /* Groups are iterated in sorted snapshot order, so the first group    */
  /* encountered has the lowest draw_order among its children.           */
  /* ------------------------------------------------------------------ */
  Map<int, LayerGroup *> group_by_parent_id;
  for (const LayerSnapshot &snap : snapshots) {
    if (!group_by_parent_id.contains(snap.parent_id)) {
      std::string group_name = "Group_" + std::to_string(snap.parent_id);
      LayerGroup &new_group  = gp->add_layer_group(group_name.c_str(), false);
      group_by_parent_id.add(snap.parent_id, &new_group);
      std::cout << "  Created group \"" << group_name
                << "\" for parent_id=" << snap.parent_id << "\n";
    }
  }

  std::cout << "[GP Hierarchy] Unique groups created: "
            << group_by_parent_id.size() << "\n";

  /* ------------------------------------------------------------------ */
  /* Move each layer into its target group and apply per-layer           */
  /* properties. Attribute values come from the snapshot, so they are   */
  /* unaffected by the reordering that move_node_into triggers.          */
  /* ------------------------------------------------------------------ */
  for (const LayerSnapshot &snap : snapshots) {
    LayerGroup *target_group = group_by_parent_id.lookup(snap.parent_id);
    std::cout << "  Moving \"" << snap.layer->name()
              << "\" into \""   << target_group->name() << "\"\n";

    gp->move_node_into(snap.layer->as_node(), *target_group);

    snap.layer->opacity    = snap.opacity;
    snap.layer->blend_mode = snap.blend_mode;
    snap.layer->set_visible(!snap.hidden);
  }

  /* ------------------------------------------------------------------ */
  /* Build a layer_id → layer name map for mask resolution.             */
  /* Done after all moves because move_node_into can rename layers via  */
  /* unique-name enforcement — names are stable after this point.        */
  /* ------------------------------------------------------------------ */
  Map<int, std::string> name_by_layer_id;
  for (const LayerSnapshot &snap : snapshots) {
    if (snap.layer_id >= 0) {
      name_by_layer_id.add(snap.layer_id, std::string(snap.layer->name()));
    }
  }

  /* ------------------------------------------------------------------ */
  /* Apply masks. A mask is a reference by name to another layer stored  */
  /* in the masked layer's ListBase. The masking layer is looked up via  */
  /* layer_id → name. GP_LAYER_TREE_NODE_HIDE_MASKS is set by default   */
  /* on new layers, so we clear it when a mask is actually assigned.     */
  /* ------------------------------------------------------------------ */
  for (const LayerSnapshot &snap : snapshots) {
    if (snap.mask_id < 0) {
      continue;
    }
    const std::string *mask_name = name_by_layer_id.lookup_ptr(snap.mask_id);
    if (!mask_name) {
      std::cout << "  [GP Hierarchy] Warning: mask_id=" << snap.mask_id
                << " has no matching layer_id for \""
                << snap.layer->name() << "\"\n";
      continue;
    }

    /* Clear the flag so the mask is active on this layer. */
    snap.layer->as_node().flag &= ~GP_LAYER_TREE_NODE_HIDE_MASKS;

    /* LayerMask(StringRef name) constructor confirmed in BKE_grease_pencil.hh. */
    LayerMask *new_mask = MEM_new<LayerMask>(__func__, mask_name->c_str());
    BLI_addtail(&snap.layer->masks,
                reinterpret_cast<GreasePencilLayerMask *>(new_mask));

    std::cout << "  Masked \"" << snap.layer->name()
              << "\" by \""     << *mask_name << "\"\n";
  }

  /* Summary shown on the node itself. */
  const std::string summary = std::to_string(layer_count) + " layers -> " +
                               std::to_string(group_by_parent_id.size()) + " groups";
  params.error_message_add(NodeWarningType::Info, summary);
  std::cout << "[GP Hierarchy] Done. " << summary << "\n";

  params.set_output("Grease Pencil", std::move(geometry_set));
}

static void node_register()
{
  static bke::bNodeType ntype;

  geo_node_type_base(&ntype, "GeometryNodeGreasePencilHierarchy", GEO_NODE_GREASE_PENCIL_HIERARCHY);
  ntype.ui_name = "Layered Grease Pencil Hierarchy";
  ntype.ui_description =
      "Convert a flat Grease Pencil layer schema to hierarchical Grease Pencil by enforcing"
      " layer properties from attributes";
  ntype.enum_name_legacy = "GREASE_PENCIL_HIERARCHY";
  ntype.nclass = NODE_CLASS_GEOMETRY;
  ntype.geometry_node_execute = node_geo_exec;
  ntype.declare = node_declare;
  bke::node_type_size(ntype, 170, 100, 320);

  bke::node_register_type(ntype);
}
NOD_REGISTER_NODE(node_register)

}  // namespace blender::nodes::node_geo_grease_pencil_hierarchy_cc
