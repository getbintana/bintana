/* `Title` is declared, `Note` is only read, and `Padding` is the runtime's. */
export class Card extends Component {
    get Title() { return this.title || ""; }
    set Title(v) { this.title = v; }
    Show() { return `${this.Title} ${this.Note}`; }
}
export class WideCard extends Card { }
