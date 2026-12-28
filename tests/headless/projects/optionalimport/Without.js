/* The one that says it can do without, and the two ways of saying it wrong. */
import optional { Greeting as Hello, Nope } from "greeting";
import optional { Nothing as None } from "nowhere";
import optional { Plain } from "plain";
import optional { HERE } from "./Unlisted.js";

export const WITHOUT = [Hello, Nope, None, Plain, HERE];
