
# Licensing

AquaLinkD is dual-licensed. You may use it under either the **GNU General Public License v2.0 (GPLv2)** or a **Commercial License**, depending on how you deploy or distribute it.

---

## 1. Open Source License (GPLv2)

For personal, hobbyist, and open-source use, AquaLinkD is available free of charge under the terms of the [GNU General Public License v2.0 (GPLv2)](LICENSE).

This license allows you to use, modify, and redistribute AquaLinkD, provided that any derivative works or modifications are also released under the GPLv2 with full access to their source code and accompanying documentation.

---

## 2. Independent Integrations & Single-Site Deployments

You do **not** need a commercial license (and do not need to open-source your own application) if **all** of the following apply:

1. **Unmodified AquaLinkD:** You are running an unmodified build of AquaLinkD as a separate process.
2. **API / Network Separation:** Your custom software, dashboard, or home automation system communicates with AquaLinkD strictly over its documented network interfaces (e.g., HTTP API, WebSockets, MQTT) rather than linking to or embedding AquaLinkD's source code.
3. **No Rebranding or Redistribution:** You are not rebranding AquaLinkD, bundling it into a mass-produced hardware appliance, or reselling it as your own product.
4. **Disclosure & Warranty:** You clearly disclose to the end user/client that AquaLinkD is open-source software, provided **"as is,"** with **no warranty or commercial support implied**.

*(Examples: A homeowner or independent integrator setting up Home Assistant, Node-RED, or a custom web dashboard at a single residence or vacation rental property.)*

> **Security Note for Integrators:** AquaLinkD does not include built-in user authentication and must **never** be exposed directly to the public internet. Any external backend, reverse proxy, or remote access layer is solely responsible for authentication, access control, and network isolation.

---

## 3. Commercial License

A **Commercial License** is required if you intend to:

* **Modify** AquaLinkD source code and distribute or deploy it as part of a closed-source/proprietary product or service.
* **Embed or bundle** AquaLinkD into a commercial hardware product, pre-configured device, or appliance for resale or multi-site deployment.
* **Productize** a multi-customer or multi-property commercial solution that relies on AquaLinkD.
* Receive **formal commercial support, indemnification, or priority updates** from the maintainers.

---

## Disclaimer

AquaLinkD is provided without warranty of any kind, express or implied, including but not limited to the warranties of merchantability, fitness for a particular purpose, and noninfringement. In no event shall the authors or copyright holders be liable for any claim, damages, or other liability arising from the use of this software—including equipment damage, chemical dosing issues, or unauthorized remote access.

<!--   Pre Dec 2026
# License types
## Non Commercial Project

All non commercial projects can be run using our open source code under GPLv2 licensing. As long as your project remains in this category there is no charge.

## Prototyping

If you are working on a prototype that may lead to a commercial product, you can start off using the Open Source Code under GPLv2 for free. However, once the project is commercialised, you need to change to a Commercial license.

## Commercial Application

Once your end device or application is commercial you need to either open the source code of your end product completely to continue using aqualinkd free of charge under GPLv2 license or alternatively purchase a Commercial license.

If you are unsure which type of license is right for you, contact us to discuss.

## aqualinkd Commercial License
The right to develop and modify the software to embed in your own products
Ability to redistribute your products with aqualinkd included
Option to access Software Maintenance & Support for updates, upgrades and technical support
Our license model is simple and includes full access to source code and accompanying documentation. If your needs require a custom license, we’d be happy to work on a solution with you.

## Non Compliance and License Incompatibilities
Integrating aqualinkd software in a commercial product without fully releasing your source code or purchasing a commercial license can have legal ramifications. You agree to the terms under GPLv2 as you integrate our source code.

Incompatibilities, through taking different components of different sources and ignoring any license restrictions, can result in the software pieces you choose not to be permitted to be used in a single product.
-->