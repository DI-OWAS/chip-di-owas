/******************************************************************************
 * @file    DC_CNN_HW_ComputeUpSampleCommand.h
 * @authors Oleksandr Karpenko, Frederik Lange, Maximilian Singh
 *          DC Vision Systems GmbH
 * @brief   Hardware compute command for nearest-neighbor upsample
 * @version 1.0.0
 * @date    2026-12-03
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * Copyright (c) 2025 DC Vision Systems GmbH
 ******************************************************************************/

#pragma once

#include "DC_CNN_HW_Command.h"
#include "DC_CNN_HW_Parameters.h"

#include <vector>

namespace DC_ConvNet {

    /**
     * @brief Hardware compute command describing an upsample instruction.
     *
     * The command encapsulates parameters needed by the HW compute engine to process
     * one output row for a subset of channels using nearest-neighbor upsampling.
     */
    class DC_CNN_HW_ComputeUpSampleCommand final : public DC_CNN_HW_Command {
    public:
        /**
         * @brief Construct an upsample compute command
         *
         * @param instruction_params Parameters describing one upsample compute step
         */
        DC_CNN_HW_ComputeUpSampleCommand(const DC_HW_Params_Instruction& instruction_params) noexcept
            : DC_CNN_HW_Command(InstructionType::COMPUTE_UPSAMPLE)
            , m_instruction_params(instruction_params) {}

        /**
         * @brief Access the stored instruction parameters
         * @return const DC_HW_Params_Instruction& Instruction parameter block
         */
        const DC_HW_Params_Instruction& get_params() const noexcept { return m_instruction_params; }

        /**
         * @brief Serialize this command for the HW FIFO (currently a stub)
         * @return std::vector<unsigned char> Encoded bytes
         */
        std::vector<unsigned char> serialize() const override { return {}; }

    private:
        DC_HW_Params_Instruction m_instruction_params;
    };

} // namespace DC_ConvNet