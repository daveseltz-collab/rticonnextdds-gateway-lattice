#pragma once

/**
 * @file LatticeAdapterPlugin.hpp
 * @brief C entry point for the RTI Routing Service Anduril Lattice Adapter Plugin.
 */

#include <rti/routing/adapter/AdapterPlugin.hpp>

/**
 * @brief Entry point registered under `<adapter_plugin><create_function>` in an
 *        RTI Routing Service XML configuration file.
 */
extern "C" RTI_USER_DLL_EXPORT
struct RTI_RoutingServiceAdapterPluginExt*
RTI_RS_Lattice_AdapterPlugin_create(
        const struct RTI_RoutingServiceProperties* properties,
        RTI_RoutingServiceEnvironment* environment);
