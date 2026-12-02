/*
 * This file is part of libqbox
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries. All Rights Reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

/**
 * @file i2c_multi_slave_backend.h
 * @brief Register-file I2C slaves for a biflow I2C master.
 *
 * One biflow socket, backend_socket_<address>, is created for every 7-bit
 * address in slave_addresses. Each slave has 256 byte registers and a
 * register pointer:
 * - a write sets the pointer from its first byte and stores the following
 *   bytes from there; the pointer itself is not advanced by a write.
 * - a read returns data_length bytes from the pointer and advances it.
 * - a combined write/read (command 3) performs the write, then the read.
 * As for other biflow backends, a transaction carries streaming_width bytes.
 */

#ifndef _GS_I2C_MULTI_SLAVE_BACKEND_H_
#define _GS_I2C_MULTI_SLAVE_BACKEND_H_

#include <systemc>
#include <tlm.h>
#include <cci_configuration>
#include <cciutils.h>
#include <ports/biflow-socket.h>
#include <scp/report.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class i2c_multi_slave_backend : public sc_core::sc_module
{
    SCP_LOGGER();

    using socket_type = gs::biflow_socket<i2c_multi_slave_backend>;

    /* Combined write/read command sent by the QUP I2C master in addition to TLM read and write. */
    static constexpr uint32_t WRITE_READ_COMMAND = 3;

    struct i2c_slave {
        std::unique_ptr<socket_type> socket;
        std::array<uint8_t, 256> registers{};
        uint8_t pointer = 0;
    };
    std::unordered_map<uint64_t, i2c_slave> m_slaves;

    void write(i2c_slave& slave, const uint8_t* data, uint32_t length)
    {
        if (length == 0) return;
        slave.pointer = data[0];
        for (uint32_t i = 1; i < length; i++) slave.registers[static_cast<uint8_t>(slave.pointer + i - 1)] = data[i];
    }

    void read(uint64_t address, i2c_slave& slave, uint32_t length)
    {
        tlm::tlm_generic_payload reply;
        reply.set_command(tlm::TLM_WRITE_COMMAND);
        reply.set_address(address);
        reply.set_data_length(length);
        slave.socket->set_default_txn(reply);
        for (uint32_t i = 0; i < length; i++) slave.socket->enqueue(slave.registers[slave.pointer++]);
    }

public:
    cci::cci_param<std::vector<unsigned int>> p_slave_addresses;

    i2c_multi_slave_backend(sc_core::sc_module_name name)
        : sc_core::sc_module(name)
        , p_slave_addresses("slave_addresses",
                            gs::cci_get_vector<unsigned int>(cci::cci_get_broker(),
                                                             std::string(sc_module::name()) + ".slave_addresses"),
                            "7-bit I2C slave addresses, one backend_socket_<address> is created for each")
    {
        for (unsigned int address : p_slave_addresses.get_value()) {
            if (address > 0x7f) SCP_FATAL(())("Invalid 7-bit I2C slave address 0x{:x}", address);
            auto [entry, inserted] = m_slaves.try_emplace(address);
            if (!inserted) SCP_FATAL(())("Duplicate I2C slave address 0x{:x}", address);
            i2c_slave& slave = entry->second;
            slave.socket = std::make_unique<socket_type>(("backend_socket_" + std::to_string(address)).c_str());
            slave.socket->register_b_transport(this, &i2c_multi_slave_backend::b_transport);
        }
    }

    /** Return the socket of a configured slave address, or nullptr. */
    socket_type* slave_socket_for(uint8_t address)
    {
        auto found = m_slaves.find(address);
        return found != m_slaves.end() ? found->second.socket.get() : nullptr;
    }

    void end_of_elaboration() override
    {
        for (auto& [address, slave] : m_slaves) slave.socket->can_receive_any();
    }

    void b_transport(tlm::tlm_generic_payload& txn, sc_core::sc_time&)
    {
        const uint64_t address = txn.get_address();
        auto found = m_slaves.find(address);
        if (found == m_slaves.end()) {
            SCP_WARN(())("No slave at address 0x{:x}", address);
            txn.set_response_status(tlm::TLM_ADDRESS_ERROR_RESPONSE);
            return;
        }
        i2c_slave& slave = found->second;
        const uint32_t command = txn.get_command();
        if (command == tlm::TLM_WRITE_COMMAND) {
            write(slave, txn.get_data_ptr(), txn.get_streaming_width());
        } else if (command == WRITE_READ_COMMAND) {
            write(slave, txn.get_data_ptr(), txn.get_streaming_width());
            read(address, slave, txn.get_data_length());
        } else if (command == tlm::TLM_READ_COMMAND) {
            read(address, slave, txn.get_data_length());
        } else {
            SCP_WARN(())("Unsupported command {} for slave 0x{:x}", command, address);
            txn.set_response_status(tlm::TLM_COMMAND_ERROR_RESPONSE);
            return;
        }
        SCP_DEBUG(())("Slave 0x{:x} command {}, register pointer 0x{:x}", address, command, slave.pointer);
        txn.set_response_status(tlm::TLM_OK_RESPONSE);
    }
};

extern "C" void module_register();

#endif // _GS_I2C_MULTI_SLAVE_BACKEND_H_
