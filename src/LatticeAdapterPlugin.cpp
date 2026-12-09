/**
 * @file LatticeAdapterPlugin.cpp
 * @brief Top-level RTI Routing Service AdapterPlugin factory for Anduril Lattice.
 */

#include "LatticeAdapterPlugin.hpp"
#include "LatticeConnection.hpp"

namespace {

class LatticeAdapterPlugin : public rti::routing::adapter::AdapterPlugin {
public:
    explicit LatticeAdapterPlugin(const rti::routing::PropertySet&) {}

    rti::routing::adapter::Connection* create_connection(
            rti::routing::adapter::StreamReaderListener*,
            rti::routing::adapter::StreamReaderListener*,
            const rti::routing::PropertySet& properties) override
    {
        return new rti::gateway::lattice::LatticeConnection(properties);
    }

    void delete_connection(rti::routing::adapter::Connection* connection) override
    {
        delete connection;
    }

    rti::config::LibraryVersion get_version() const override
    {
        return rti::config::LibraryVersion(1, 0, 0, '0');
    }
};

} // namespace

struct RTI_RoutingServiceAdapterPluginExt*
RTI_RS_Lattice_AdapterPlugin_create(
        const struct RTI_RoutingServiceProperties* native_properties,
        RTI_RoutingServiceEnvironment* environment)
{
    rti::routing::PropertySet properties;
    rti::routing::PropertyAdapter::add_properties_from_native(
            properties,
            native_properties);
    try {
        return rti::routing::adapter::detail::AdapterForwarder::create_plugin(
                new LatticeAdapterPlugin(properties));
    } catch (const std::exception& ex) {
        RTI_RoutingServiceEnvironment_set_error(environment, "%s", ex.what());
    } catch (...) {
        RTI_RoutingServiceEnvironment_set_error(
                environment,
                "Unexpected exception creating LatticeAdapterPlugin");
    }
    return nullptr;
}
