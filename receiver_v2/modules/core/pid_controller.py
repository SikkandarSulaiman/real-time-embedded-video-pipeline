#!/usr/bin/env python3
"""
PID controller module for WiFi-BLE Video Transfer application.
Implements a simple PID controller for transmission power control.
"""

from ..config import PID_KP, PID_KI, PID_KD, PID_I_LIMIT, PID_OUT_LIMIT


class SimplePID:
    """
    Simple PID controller implementation.
    
    Used for controlling transmission power based on throughput feedback.
    """
    
    def __init__(self, kp: float = PID_KP, ki: float = PID_KI, kd: float = PID_KD, 
                 i_limit: float = PID_I_LIMIT, out_limit: float = PID_OUT_LIMIT):
        """
        Initialize PID controller.
        
        Args:
            kp: Proportional gain
            ki: Integral gain
            kd: Derivative gain
            i_limit: Integral term limit
            out_limit: Output limit
        """
        self.kp = kp
        self.ki = ki
        self.kd = kd
        self.i_limit = i_limit
        self.out_limit = out_limit
        
        self.integral = 0.0
        self.prev_error = 0.0

    def reset(self) -> None:
        """Reset controller state."""
        self.integral = 0.0
        self.prev_error = 0.0

    def step(self, error: float, dt: float) -> float:
        """
        Compute PID output for given error and time step.
        
        Args:
            error: Current error value (target - measured)
            dt: Time step since last update
            
        Returns:
            float: PID controller output
        """
        # Proportional term
        p_term = self.kp * error
        
        # Integral term with windup protection
        self.integral += error * dt
        if self.integral > self.i_limit:
            self.integral = self.i_limit
        elif self.integral < -self.i_limit:
            self.integral = -self.i_limit
        i_term = self.ki * self.integral
        
        # Derivative term
        if dt > 0:
            derivative = (error - self.prev_error) / dt
        else:
            derivative = 0.0
        d_term = self.kd * derivative
        
        # Compute total output
        output = p_term + i_term + d_term
        
        # Apply output limits
        if output > self.out_limit:
            output = self.out_limit
        elif output < -self.out_limit:
            output = -self.out_limit
            
        # Store error for next iteration
        self.prev_error = error
        
        return output
    
    def get_state(self) -> dict:
        """Get current controller state for debugging."""
        return {
            'integral': self.integral,
            'prev_error': self.prev_error,
            'kp': self.kp,
            'ki': self.ki,
            'kd': self.kd
        }