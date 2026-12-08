//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brain_scene_tree.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainSceneTree: the objects of a brain scene as a tree (subjects with their surfaces, BEM, sensors,
 *           dipoles, source spaces, digitizer points, networks), with visibility, colour, opacity and transform per
 *           object. Replaces the Qt-only BrainTreeModel and its tree items of mne_viz_qt.
 */

#ifndef VIZ_BRAIN_SCENE_TREE_H
#define VIZ_BRAIN_SCENE_TREE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/viz/figures/style.h>
#include <mne/viz/models/item_tree.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class BEMSurface;
class ConnectivityNetwork;
class Dipole;
class FreeSurferAnnotation;
class FreeSurferSurface;
class SourceSpaces;
class DigPoint;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief The objects of a brain scene as a tree, which a BrainSceneView shows and a form or panel lists.
 *
 * Subjects hold hemispheres ("lh", "rh") with their cortical surfaces and the BEM surfaces; sensors are grouped by
 * type ("MEG/Grad", "MEG/Mag", "EEG"), digitizer points by kind (cardinal, HPI, EEG, extra). Every object has a
 * visibility, a colour, an opacity and a transform (applied after the head-to-MRI transform for objects in head
 * coordinates). The structure and texts are an ItemTree (items()), so any view of item trees shows it; the actions
 * setVisible(), setColor(), setAlpha() and setTransform() act on one node, a group passes visibility on to its
 * children. Listeners hear about inserted, changed and removed nodes.
 *
 * @code
 * BrainSceneTree tree;
 * view.setTree(&tree); // a BrainSceneView
 * tree.addSurface("sample", "lh", "pial", lhPial);
 * tree.addAnnotation("sample", "lh", lhAparc);
 * tree.setVisible(tree.find({"sample", "lh", "pial"}), false);
 * @endcode
 *
 * @snippet ex_fs_surface/main.cpp brain_scene_tree_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT BrainSceneTree
{
public:
    /** @brief What a node holds. */
    enum class Kind
    {
        Group,       /**< A subject, hemisphere or a group of sensors; holds only children. */
        Surface,     /**< A cortical surface with an optional annotation. */
        BEM,         /**< A BEM surface. */
        Sensor,      /**< One sensor: a position, a size and an optional coil orientation. */
        Dipoles,     /**< A set of dipoles. */
        SourceSpace, /**< The source points of one hemisphere. */
        Digitizer,   /**< Digitizer points of one kind. */
        Network      /**< A connectivity network. */
    };

    /** @brief The kind of digitizer points. */
    enum class DigitizerKind
    {
        Cardinal, /**< Nasion, LPA and RPA. */
        HPI,      /**< Head position indicator coils. */
        EEG,      /**< EEG electrode positions. */
        Extra     /**< Head shape points. */
    };

    /** @brief A cortical surface and its annotation. */
    struct SurfaceData
    {
        std::shared_ptr<const mne::FreeSurferSurface> surface;       /**< Geometry. */
        std::shared_ptr<const mne::FreeSurferAnnotation> annotation; /**< Atlas; nullptr for none. */
    };

    /** @brief A sensor. */
    struct SensorData
    {
        Eigen::Vector3f position = Eigen::Vector3f::Zero(); /**< Position. */
        float scale = 0.01f;                                /**< Size in metres. */
        std::optional<Eigen::Matrix4f> orientation;         /**< Coil orientation (rotation), if any. */
    };

    /** @brief Points drawn as spheres: a source space or digitizer points. */
    struct PointData
    {
        std::vector<Eigen::Vector3f> positions;    /**< Positions. */
        std::vector<std::string> names;            /**< Name per point; may be empty. */
        float scale = 0.001f;                      /**< Sphere radius in metres. */
        DigitizerKind kind = DigitizerKind::Extra; /**< Kind of digitizer points. */
    };

    /** @brief What a node holds besides its common properties. */
    using Payload = std::variant<std::monostate, SurfaceData, std::shared_ptr<const mne::BEMSurface>, SensorData,
                                 std::shared_ptr<const mne::Dipole>, PointData, std::string>;

    /** @brief One object of the scene. */
    struct Node
    {
        Kind kind = Kind::Group;                                 /**< What the node holds. */
        bool visible = true;                                     /**< Whether it is drawn. */
        Color color = Color::white();                            /**< Colour. */
        float alpha = 1.0f;                                      /**< Opacity, 0 to 1. */
        Eigen::Matrix4f transform = Eigen::Matrix4f::Identity(); /**< Transform of the object. */
        Payload payload;                                         /**< Data of the object; a network holds its object key. */
    };

    /** @brief The property a change concerns. */
    enum class Property
    {
        Visible,   /**< Visibility. */
        Color,     /**< Colour or opacity. */
        Transform, /**< Transform. */
        Annotation /**< The annotation of a surface. */
    };

    /** @brief A change of the tree. */
    struct Change
    {
        /** @brief What happened to the node. */
        enum class Type
        {
            Inserted, /**< The node and its subtree were added. */
            Changed,  /**< A property of the node changed. */
            Removed   /**< The node and its subtree are about to be removed; they still exist. */
        };
        Type type = Type::Changed;             /**< What happened. */
        int id = -1;                           /**< The node. */
        Property property = Property::Visible; /**< The property, for Changed. */
    };

    //=========================================================================================================
    /**
     * An empty tree.
     *
     * @since 3.0.0
     */
    BrainSceneTree();

    ~BrainSceneTree();

    BrainSceneTree(const BrainSceneTree&) = delete;
    BrainSceneTree& operator=(const BrainSceneTree&) = delete;

    //=========================================================================================================
    /**
     * Adds a cortical surface under subject and hemisphere, which are created when missing.
     *
     * @param[in] subject    Subject name.
     * @param[in] hemi       Hemisphere, "lh" or "rh".
     * @param[in] surfType   Surface type, e.g. "pial"; the node's text.
     * @param[in] surface    Geometry.
     *
     * @return The id of the new node.
     *
     * @since 3.0.0
     */
    int addSurface(const std::string& subject, const std::string& hemi, const std::string& surfType, const mne::FreeSurferSurface& surface);

    //=========================================================================================================
    /**
     * Gives every surface of a hemisphere an annotation.
     *
     * @param[in] subject      Subject name.
     * @param[in] hemi         Hemisphere.
     * @param[in] annotation   Atlas.
     *
     * @return Whether the hemisphere had a surface.
     *
     * @since 3.0.0
     */
    bool addAnnotation(const std::string& subject, const std::string& hemi, const mne::FreeSurferAnnotation& annotation);

    //=========================================================================================================
    /**
     * Adds a BEM surface under a subject, coloured by its id: head reddish, outer skull greenish, inner skull bluish.
     *
     * @param[in] subject   Subject name.
     * @param[in] bemName   Name, e.g. "head"; the node's text.
     * @param[in] bemSurf   Surface.
     *
     * @return The id of the new node.
     *
     * @since 3.0.0
     */
    int addBemSurface(const std::string& subject, const std::string& bemName, const mne::BEMSurface& bemSurf);

    /** @brief A sensor to add. */
    struct Sensor
    {
        std::string name; /**< Channel name; the node's text. */
        SensorData data;  /**< Position, size, orientation. */
        Color color;      /**< Colour. */
    };

    //=========================================================================================================
    /**
     * Adds a group of sensors at the top level.
     *
     * @param[in] type      Group text, e.g. "MEG/Grad", "MEG/Mag" or "EEG".
     * @param[in] sensors   The sensors.
     *
     * @return The id of the group.
     *
     * @since 3.0.0
     */
    int addSensors(const std::string& type, std::span<const Sensor> sensors);

    //=========================================================================================================
    /**
     * Adds a set of dipoles at the top level, named "Dipoles".
     *
     * @param[in] set   The dipoles.
     *
     * @return The id of the new node.
     *
     * @since 3.0.0
     */
    int addDipoles(const mne::Dipole& set);

    //=========================================================================================================
    /**
     * Adds the digitizer points, one node per kind under a "Digitizer" group, coloured and sized by kind.
     *
     * @param[in] digitizerPoints   The points, in head coordinates.
     *
     * @return The id of the group, or -1 for no points.
     *
     * @since 3.0.0
     */
    int addDigitizerData(std::span<const mne::DigPoint> digitizerPoints);

    //=========================================================================================================
    /**
     * Adds the used source points of each hemisphere ("LH", "RH") under a "Source Space" group.
     *
     * @param[in] srcSpace   The source space.
     *
     * @return The id of the group.
     *
     * @since 3.0.0
     */
    int addSourceSpace(const mne::SourceSpaces& srcSpace);

    //=========================================================================================================
    /**
     * Adds a connectivity network at the top level.
     *
     * @param[in] network   The network; only its name and method are used.
     * @param[in] name      Text of the node; empty for the network's method or "Network".
     *
     * @return The id of the new node; its payload is the object key "net_<name>".
     *
     * @since 3.0.0
     */
    int addNetwork(const mne::ConnectivityNetwork& network, const std::string& name = "Network");

    //=========================================================================================================
    /**
     * Removes a node with its subtree.
     *
     * @param[in] id   The node; unknown ids are ignored.
     *
     * @since 3.0.0
     */
    void remove(int id);

    //=========================================================================================================
    /**
     * Removes every node.
     *
     * @since 3.0.0
     */
    void clear();

    //=========================================================================================================
    /**
     * @param[in] id   A node.
     *
     * @return Whether it exists.
     *
     * @since 3.0.0
     */
    bool contains(int id) const
    {
        return m_nodes.contains(id);
    }

    //=========================================================================================================
    /**
     * @param[in] id   An existing node.
     *
     * @return Its properties and data.
     *
     * @since 3.0.0
     */
    const Node& node(int id) const;

    /** @param[in] id   An existing node. @return Its text. @since 3.0.0 */
    const std::string& text(int id) const
    {
        return m_items.node(id).text;
    }

    /** @param[in] id   An existing node. @return Its parent, -1 for a top-level node. @since 3.0.0 */
    int parent(int id) const
    {
        return m_items.node(id).parent;
    }

    /** @param[in] id   A node, -1 for the top level. @return Its children in order. @since 3.0.0 */
    const std::vector<int>& children(int id) const
    {
        return id < 0 ? m_items.roots() : m_items.children(id);
    }

    //=========================================================================================================
    /**
     * @param[in] path   Texts from a top-level node down, e.g. {"sample", "lh", "pial"}.
     *
     * @return The id of the node, or -1.
     *
     * @since 3.0.0
     */
    int find(std::span<const std::string> path) const;

    //=========================================================================================================
    /**
     * @param[in] path   Texts from a top-level node down.
     *
     * @return The id of the node, or -1.
     *
     * @since 3.0.0
     */
    int find(std::initializer_list<std::string> path) const
    {
        return find(std::span<const std::string>(path.begin(), path.size()));
    }

    /** @return Every node in depth-first order. @since 3.0.0 */
    std::vector<int> nodes() const;

    /** @return Number of nodes. @since 3.0.0 */
    int count() const
    {
        return static_cast<int>(m_nodes.size());
    }

    //=========================================================================================================
    /**
     * Shows or hides a node; a group passes it on to its children.
     *
     * @param[in] id        The node.
     * @param[in] visible   Whether it is drawn.
     *
     * @since 3.0.0
     */
    void setVisible(int id, bool visible);

    //=========================================================================================================
    /**
     * @param[in] id      The node.
     * @param[in] color   Colour; its alpha multiplies with the node's opacity.
     *
     * @since 3.0.0
     */
    void setColor(int id, Color color);

    //=========================================================================================================
    /**
     * @param[in] id      The node.
     * @param[in] alpha   Opacity, clamped to 0 to 1.
     *
     * @since 3.0.0
     */
    void setAlpha(int id, float alpha);

    //=========================================================================================================
    /**
     * @param[in] id          The node.
     * @param[in] transform   Transform of the object.
     *
     * @since 3.0.0
     */
    void setTransform(int id, const Eigen::Matrix4f& transform);

    //=========================================================================================================
    /**
     * @param[in] id   An existing node.
     *
     * @return Its colour with the alpha multiplied by the node's opacity.
     *
     * @since 3.0.0
     */
    Color effectiveColor(int id) const;

    /** @return The structure and texts, for views of item trees. @since 3.0.0 */
    ItemTree& items()
    {
        return m_items;
    }

    /** @return The structure and texts. @since 3.0.0 */
    const ItemTree& items() const
    {
        return m_items;
    }

    //=========================================================================================================
    /**
     * Adds a listener for changes.
     *
     * @param[in] listener   Called after insertions and property changes, and before removals.
     *
     * @return An id for removeListener().
     *
     * @since 3.0.0
     */
    int addListener(std::function<void(const Change&)> listener);

    /** @param[in] id   A listener id of addListener(). @since 3.0.0 */
    void removeListener(int id);

private:
    int add(const std::string& text, int parent, Node node);
    int childNamed(int parent, const std::string& text) const;
    int subjectNode(const std::string& subject);
    void notify(const Change& change) const;
    void forgetSubtree(int id);
    void appendPreorder(int id, std::vector<int>& result) const;

    ItemTree m_items;                                              /**< Structure and texts. */
    std::map<int, Node> m_nodes;                                   /**< Properties and data by node id. */
    std::map<int, std::function<void(const Change&)>> m_listeners; /**< Listeners by id. */
    int m_nextListener = 1;                                        /**< Id of the next listener. */
};

} // namespace mne::viz

#endif // VIZ_BRAIN_SCENE_TREE_H
