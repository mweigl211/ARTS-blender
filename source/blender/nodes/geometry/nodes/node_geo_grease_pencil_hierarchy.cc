/* SPDX-FileCopyrightText: 2026 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include <algorithm>

#include "BKE_grease_pencil.hh"

#include "node_geometry_util.hh"

namespace blender::nodes::node_geo_grease_pencil_hierarchy_cc {

static void node_declare(NodeDeclarationBuilder &b)
{
  b.add_input<decl::Geometry>("Grease Pencil")
      .supported_type(bke::GeometryComponent::Type::GreasePencil)
      .description(
          "Grease Pencil geometry containing flat hierarchy attributes (layerID/parentID)");
  b.add_output<decl::Geometry>("Grease Pencil").propagate_all();
}

static void node_geo_exec(GeoNodeExecParams params)
{
  using namespace bke::greasepencil;

  GeometrySet geometry_set = params.extract_input<GeometrySet>("Grease Pencil");
  GreasePencil *gp = geometry_set.get_grease_pencil_for_write();
  if (!gp) {
    params.error_message_add(NodeWarningType::Warning, "No Grease Pencil data found");
    params.set_default_remaining_outputs();
    return;
  }

  bke::AttributeAccessor attr = gp->attributes();

  bke::AttributeReader<int> parent_ids_reader = attr.lookup<int>("parent_id",
                                                                 bke::AttrDomain::Layer);
  if (!parent_ids_reader) {
    params.error_message_add(NodeWarningType::Warning,
                             "Missing required attribute: \"parent_id\" (Layer domain, int)");
    params.set_output("Grease Pencil", std::move(geometry_set));
    return;
  }

  VArray<int> parent_ids  = parent_ids_reader.varray;
  VArray<float> opacities = attr.lookup_or_default<float>(
      "opacity", bke::AttrDomain::Layer, 1.0f).varray;
  VArray<int> blend_modes = attr.lookup_or_default<int>(
      "blend_mode", bke::AttrDomain::Layer, int(GP_LAYER_BLEND_NONE)).varray;
  VArray<bool> hidden     = attr.lookup_or_default<bool>(
      "hide", bke::AttrDomain::Layer, false).varray;

  struct LayerSnapshot {
    Layer *layer;
    int parent_id;
    float opacity;
    int8_t blend_mode;
    bool hidden;
  };

  Span<Layer *> initial_layers = gp->layers_for_write();
  const int layer_count = initial_layers.size();

  std::cout << "[GP Hierarchy] Layers found: " << layer_count << "\n";

  Vector<LayerSnapshot> snapshots;
  snapshots.reserve(layer_count);
  for (const int i : initial_layers.index_range()) {
    snapshots.append({initial_layers[i],
                      parent_ids[i],
                      opacities[i],
                      int8_t(blend_modes[i]),
                      hidden[i]});
    std::cout << "  Layer[" << i << "] \""
              << initial_layers[i]->name()
              << "\" parent_id=" << parent_ids[i]
              << " opacity=" << opacities[i]
              << " blend_mode=" << blend_modes[i]
              << " hidden=" << hidden[i] << "\n";
  }

  /* Create groups. */
  Map<int, LayerGroup *> group_by_parent_id;
  for (const LayerSnapshot &snap : snapshots) {
    if (!group_by_parent_id.contains(snap.parent_id)) {
      std::string group_name = "Group_" + std::to_string(snap.parent_id);
      LayerGroup &new_group = gp->add_layer_group(group_name.c_str(), false);
      group_by_parent_id.add(snap.parent_id, &new_group);
      std::cout << "  Created group \"" << group_name
                << "\" for parent_id=" << snap.parent_id << "\n";
    }
  }

  std::cout << "[GP Hierarchy] Unique groups created: " << group_by_parent_id.size() << "\n";

  /* Move layers and apply properties. */
  for (const LayerSnapshot &snap : snapshots) {
    LayerGroup *target_group = group_by_parent_id.lookup(snap.parent_id);
    std::cout << "  Moving \"" << snap.layer->name()
              << "\" into \"" << target_group->name() << "\"\n";

    gp->move_node_into(snap.layer->as_node(), *target_group);
    snap.layer->opacity    = snap.opacity;
    snap.layer->blend_mode = snap.blend_mode;
    snap.layer->set_visible(!snap.hidden);
  }

  /* Summary on the node itself. */
  const std::string summary = std::to_string(layer_count) + " layers → " +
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
