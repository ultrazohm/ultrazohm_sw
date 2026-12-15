.. _XilinxToolchain:

================
Xilinx Toolchain
================

UltraZohm needs Vivado 2022.2 and Vitis 2022.2 or 2024.2.
The steps below install the 2022.2 tools; `Vitis 2024.2`_ lists what differs for that release.

#. Install Vivado and Vitis 2022.2: `Download Link <https://www.xilinx.com/support/download/index.html/content/xilinx/en/downloadNav/vivado-design-tools/archive.html>`_ (Xilinx account required)
#. Choose ``Xilinx Unified Installer 2022.2: Windows Self Extracting Web Installer`` or ``Xilinx Unified Installer 2022.2: Linux Self Extracting Web Installer`` depending on your operating system

    .. image:: ./images_installation/vitis_website1_2022.png

#. Choose Name, Address, email, and the rest of the data
#. Windows: run the file ``Xilinx_Unified_2022.2_1014_8888_Win64.exe`` and click next
#. Linux: right-click ``Xilinx_Unified_2022.2_1014_8888_Lin64.bin``, go to Permissions, and check the box ``Allow executing file as program``. Then call the file as a program in the terminal with ``./Xilinx_Unified_2022.2_1014_8888_Lin64.bin``.
#. Select Download and Install Now and sign in with your Xilinx user account. Click Next

    .. image:: ./images_installation/vitis_website2_2022.png

    .. note::

      If the User Authentication in the installer results in an error, even though the Xilinx account is valid, an alternative installer without the need to sign in can be downloaded.
   
    .. image:: ./images_installation/vitis_website2_5_2022.png

#. Select the specific products

    .. image:: ./images_installation/vitis_website3_2022.png

#. Install what you want and what you need. It is recommended to install as shown below. Uncheck `System Generator for DSP` and do not install it because this is not used and can lead to errors in MATLAB since this is a MATLAB toolbox. To reduce the required disk space, it is sufficient to only install the **Zynq UltraScale+ MPSoC** Devices. Other devices can be added later, but cannot be removed.

    .. image:: ./images_installation/vitis_website4_2022.png

#. Agree to all license agreements, terms, and conditions. Click Next

    .. image:: ./images_installation/vitis_website5_2022.png

#. Specify where to install

    .. image:: ./images_installation/vitis_website6_2022.png

#. Install

    .. image:: ./images_installation/vitis_website7_2022.png

#. Vitis 2022.2 only: apply the following bug fix: `Xilinx bug fix <https://support.xilinx.com/s/article/000034848?language=en_US>`_
#. Download the .zip file :download:`xsct_2022_2_patch.zip <xsct_2022_2_patch.zip>`
#. Navigate to your Vitis installation (e.g., ``D:\Xilinx\Vitis\2022.2``) and copy the content of the .zip file to this folder (override existing files in the scripts folder inside the Vitis installation)

Vitis 2024.2
************

Vitis 2024.2 builds the UltraZohm workspace from the hardware export of Vivado 2022.2, so keep Vivado 2022.2.
Install Vitis 2024.2 with the Xilinx Unified Installer 2024.2 as above; the XSCT bug fix is not needed.
The UltraZohm workspace is a classic Vitis workspace: open it with ``vitis -classic -workspace vitis/workspace`` or with the ``open`` action in :ref:`tcl_scripts`.
Under Vitis 2024.2, the scripts select the lwip220 library and the classic IDE.

Known issue: on Windows, workspace generation or a build under Vitis 2024.2 can stop with ``Permission denied`` or ``used by another process`` while Vitis copies board support package files.
Rerun the command.
