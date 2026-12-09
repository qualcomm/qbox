/*
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 *
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#ifndef _LIBQBOX_COMPONENTS_IRQ_CTRL_APLIC_SIFIVE_H
#define _LIBQBOX_COMPONENTS_IRQ_CTRL_APLIC_SIFIVE_H

#include <string>
#include <cassert>
#include <stdexcept>

#include <cci_configuration>

#include <libqemu-cxx/target/riscv.h>
#include <module_factory_registery.h>
#include <device.h>

#include <ports/target.h>
#include <ports/qemu-target-signal-socket.h>
#include <ports/qemu-initiator-signal-socket.h>

struct DeviceState;

/*
 * aplic_sifive — QBox wrapper for the libqemu "riscv.aplic" device (RISC-V AIA
 * Advanced Platform-Level Interrupt Controller).
 *
 * Direct-delivery mode (msimode=false): IRQ sources enter on irq_in[1..num_irqs]
 * (gpio_in); one irq_out per hart drives MEIP (mmode=true) or SEIP (mmode=false).
 *
 * MSI mode remains unsupported (it needs an IMSIC peer).
 * aplic_sifive_child supplies an S-mode domain through the backend's
 * existing riscv_aplic_add_child helper before realization.
 */
class aplic_sifive : public QemuDevice
{
    aplic_sifive* m_parent;
    aplic_sifive* m_child = nullptr;
    bool m_parent_linked = false;

    static QemuInstance& checked_instance(sc_core::sc_object* instance)
    {
        auto* result = dynamic_cast<QemuInstance*>(instance);
        if (!result) {
            throw std::invalid_argument("APLIC needs a QEMU instance");
        }
        return *result;
    }

    void configure_backend()
    {
        if (std::string(get_qom_type()) != "riscv.aplic" || p_msimode.get_value()) {
            throw std::invalid_argument("APLIC wrapper requires the riscv.aplic direct-delivery device");
        }
        QemuDevice::before_end_of_elaboration();
        m_dev.set_prop_int("aperture-size", p_aperture_size);
        m_dev.set_prop_int("hartid-base", p_hartid_base);
        m_dev.set_prop_int("num-harts", p_num_harts);
        m_dev.set_prop_int("iprio-mask", p_iprio_mask);
        m_dev.set_prop_int("num-irqs", p_num_irqs + 1); /* libqemu stores num_sources+1 */
        m_dev.set_prop_bool("msimode", p_msimode);
        m_dev.set_prop_bool("mmode", p_mmode);
    }
public:
    /* CCI parameters — map 1:1 to libqemu "riscv.aplic" device properties. */

    /* APLIC register window size in bytes; APLIC_SIZE(n) = 0x4000 + align32(32 * n). */
    cci::cci_param<uint64_t> p_aperture_size;
    /* Hart ID of the first hart served by this domain. */
    cci::cci_param<unsigned int> p_hartid_base;
    /* Number of harts served by this domain. */
    cci::cci_param<unsigned int> p_num_harts;
    /* Interrupt-priority mask = (1 << iprio_bits) - 1 (e.g. 0xFF for 8-bit). */
    cci::cci_param<unsigned int> p_iprio_mask;
    /* Number of interrupt sources (libqemu stores num_sources+1; +1 added below). */
    cci::cci_param<unsigned int> p_num_irqs;
    /* false = direct-delivery (MEIP/SEIP); true = MSI mode (needs IMSIC). */
    cci::cci_param<bool> p_msimode;
    /* true = M-mode domain (MEIP); false = S-mode domain (SEIP). */
    cci::cci_param<bool> p_mmode;

    /* Ports */

    /* APLIC register window (sysbus MMIO index 0). */
    QemuTargetSocket<> socket;
    /* irq_in[i] delivers source ID i; index 0 is reserved and must not be bound. Root only. */
    sc_core::sc_vector<QemuTargetSignalSocket> irq_in;
    /* Per-hart outputs (gpio_out) to MEIP/SEIP; empty in MSI mode. */
    sc_core::sc_vector<QemuInitiatorSignalSocket> irq_out;

    aplic_sifive(const sc_core::sc_module_name& name, sc_core::sc_object* o)
        : aplic_sifive(name, checked_instance(o))
    {
    }

    aplic_sifive(sc_core::sc_module_name nm, QemuInstance& inst, aplic_sifive* parent = nullptr)
        : QemuDevice(nm, inst, "riscv.aplic")
        , m_parent(parent)
        , p_aperture_size("aperture_size", 0, "APLIC register window size in bytes")
        , p_hartid_base("hartid_base", 0, "Hart ID of the first hart in this domain")
        , p_num_harts("num_harts", 0, "Number of harts served by this domain")
        , p_iprio_mask("iprio_mask", 0xFF, "Interrupt-priority mask = (1 << iprio_bits) - 1")
        , p_num_irqs("num_irqs", 0, "Number of interrupt sources")
        , p_msimode("msimode", false, "false = direct (MEIP/SEIP); true = MSI mode")
        , p_mmode("mmode", true, "true = M-mode (MEIP); false = S-mode (SEIP)")
        , socket("mem", inst)
        , irq_in("irq_in", parent ? 0 : p_num_irqs.get_value() + 1,
                 [](const char* n, int) { return new QemuTargetSignalSocket(n); })
        , irq_out("irq_out", p_num_harts, [](const char* n, int) { return new QemuInitiatorSignalSocket(n); })
    {
        if (m_parent == this) {
            throw std::invalid_argument("APLIC cannot be its own parent");
        }
        if (m_parent && &m_parent->get_qemu_inst() != &inst) {
            throw std::invalid_argument("APLIC parent and child must use the same QEMU instance");
        }
    }

    void before_end_of_elaboration() override
    {
        if (m_parent) {
            if (m_parent == this || m_parent->m_parent ||
                &m_parent->get_qemu_inst() != &get_qemu_inst() ||
                p_mmode.get_value() || !m_parent->p_mmode.get_value() ||
                p_num_irqs.get_value() != m_parent->p_num_irqs.get_value()) {
                throw std::invalid_argument("APLIC child requires an M-mode root in the same instance and matching source counts");
            }
            if (m_parent->m_child && m_parent->m_child != this) {
                throw std::invalid_argument("APLIC root supports one supervisor child");
            }
        }

        configure_backend();
        if (m_parent && !m_parent_linked) {
            // The helper checks backend source counts immediately, so configure
            // the root even if SystemC visits the child first.
            m_parent->configure_backend();
            using AddChild = void (*)(DeviceState*, DeviceState*);
            auto add_child = reinterpret_cast<AddChild>(
                m_inst.get().get_backend_symbol("riscv_aplic_add_child"));
            add_child(reinterpret_cast<DeviceState*>(m_parent->m_dev.get_qemu_obj()),
                      reinterpret_cast<DeviceState*>(m_dev.get_qemu_obj()));
            m_parent->m_child = this;
            m_parent_linked = true;
        }
    }

    void end_of_elaboration() override
    {
        QemuDevice::set_sysbus_as_parent_bus();
        QemuDevice::end_of_elaboration();

        qemu::SysBusDevice sbd(get_qemu_dev());

        socket.init(sbd, 0);

        /* IRQ sources (gpio_in); root domain only. */
        for (unsigned int i = 1; i < irq_in.size(); i++) {
            // Keep existing irq_in_N -> source N bindings. Slot zero is
            // reserved; the extra slot exposes the final valid source.
            irq_in[i].init(m_dev, i);
        }

        /*
         * Per-hart outputs. riscv.aplic exposes these as gpio-out
         * (qdev_init_gpio_out), not sysbus IRQs — so use init(m_dev, i), not
         * init_sbd(). Skipped in MSI mode, where no gpio_out lines are created.
         */
        if (!p_msimode) {
            for (unsigned int i = 0; i < p_num_harts; i++) {
                irq_out[i].init(m_dev, i);
            }
        }
    }
};

class aplic_sifive_child : public aplic_sifive
{
    static QemuInstance& checked_instance(sc_core::sc_object* instance)
    {
        auto* result = dynamic_cast<QemuInstance*>(instance);
        if (!result) {
            throw std::invalid_argument("APLIC child needs a QEMU instance");
        }
        return *result;
    }
    static aplic_sifive* checked_parent(sc_core::sc_object* parent)
    {
        auto* result = dynamic_cast<aplic_sifive*>(parent);
        if (!result) {
            throw std::invalid_argument("APLIC child needs an aplic_sifive parent");
        }
        return result;
    }
public:
    aplic_sifive_child(sc_core::sc_module_name name, sc_core::sc_object* instance, sc_core::sc_object* parent)
        : aplic_sifive(name, checked_instance(instance), checked_parent(parent))
    {
        p_mmode = false;
    }
};

extern "C" void module_register();

#endif /* _LIBQBOX_COMPONENTS_IRQ_CTRL_APLIC_SIFIVE_H */
